#include <arpa/inet.h>
#include <dirent.h>
#include <elf.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "offsets.h"

namespace {

constexpr int kPort = 27015;
constexpr const char* kPackage = "com.dts.freefireth";

struct FoundPlayer {
    uintptr_t addr = 0;
    uintptr_t nick_ptr = 0;
    uintptr_t cam_tf = 0;
    std::string nick;
};

std::atomic<int> g_pid{-1};
std::atomic<uintptr_t> g_base{0};
std::atomic<size_t> g_size{0};
std::atomic<uintptr_t> g_local_player{0};

std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;
std::atomic<bool> g_scan_truncated{false};

int g_cur_hp_off = -1;
char g_cur_hp_kind = 0;
int g_max_hp_off = -1;
char g_max_hp_kind = 0;

std::string hexv(uintptr_t v) {
    char b[32];
    snprintf(b, sizeof(b), "0x%lx", (unsigned long)v);
    return b;
}

int find_pid(const char* pkg) {
    DIR* d = opendir("/proc");
    if (!d) return -1;
    dirent* e;
    while ((e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char p[64];
        snprintf(p, sizeof(p), "/proc/%s/cmdline", e->d_name);
        int fd = open(p, O_RDONLY);
        if (fd < 0) continue;
        char buf[256] = {};
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        close(fd);
        if (n > 0 && strstr(buf, pkg)) {
            int pid = atoi(e->d_name);
            closedir(d);
            return pid;
        }
    }
    closedir(d);
    return -1;
}

bool read_mem(int pid, uintptr_t addr, void* out, size_t len) {
    if (pid < 0 || addr < 0x10000) return false;
    iovec l{out, len}, r{reinterpret_cast<void*>(addr), len};
    return process_vm_readv(pid, &l, 1, &r, 1, 0) == static_cast<ssize_t>(len);
}

bool write_mem(int pid, uintptr_t addr, const void* in, size_t len) {
    if (pid < 0 || addr < 0x10000) return false;
    iovec l{const_cast<void*>(in), len}, r{reinterpret_cast<void*>(addr), len};
    if (process_vm_writev(pid, &l, 1, &r, 1, 0) == static_cast<ssize_t>(len)) return true;

    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/mem", pid);
    int fd = open(p, O_RDWR);
    if (fd < 0) return false;
    bool ok = pwrite(fd, in, len, static_cast<off_t>(addr)) == static_cast<ssize_t>(len);
    close(fd);
    return ok;
}

template <class T>
bool rd(uintptr_t a, T& v) {
    return read_mem(g_pid.load(), a, &v, sizeof(T));
}

bool plausible_ptr(uintptr_t p) {
    return p > 0x10000 && p < 0x00007fffffffffffULL && (p % 8) == 0;
}

bool read_string(uintptr_t s, std::string& out) {
    out.clear();
    if (!plausible_ptr(s)) return false;
    int32_t len = 0;
    if (!rd(s + g_off.string_length, len)) return false;
    if (len < 2 || len > 24) return false;
    std::u16string w(len, u'\0');
    if (!read_mem(g_pid.load(), s + g_off.string_chars, w.data(), len * 2)) return false;

    int printable = 0;
    for (char16_t c : w) {
        if (c < 0x20 && c != 0) return false;
        if (c >= 0x20 && c <= 0x7e) {
            out += static_cast<char>(c);
            printable++;
        } else if (c >= 0xa0) {
            out += '?';
            printable++;
        } else {
            out += '?';
        }
    }
    return printable >= 2;
}

bool find_module(int pid, const char* module, uintptr_t& base, size_t& size) {
    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/maps", pid);
    FILE* f = fopen(p, "r");
    if (!f) return false;
    char line[512];
    uintptr_t mn = UINTPTR_MAX, mx = 0;
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        uintptr_t s = 0, e = 0, off = 0;
        char perms[8] = {}, name[256] = {};
        if (sscanf(line, "%lx-%lx %7s %lx %*s %*s %255s", &s, &e, perms, &off, name) < 4) continue;
        if (strstr(name, module)) {
            uintptr_t b = s - off;
            if (b < mn) mn = b;
            if (e > mx) mx = e;
            found = true;
        }
    }
    fclose(f);
    if (!found) return false;
    base = mn;
    size = mx - mn;
    return true;
}

struct Decoded {
    int off = -1;
    char kind = 0;
    bool direct_rt0 = false;
};

Decoded decode_getter(uint64_t rva) {
    Decoded best, fallback;
    if (g_pid < 0 || g_base == 0) return best;
    uintptr_t addr = g_base.load() + rva;
    uint32_t ins[40] = {};
    if (!read_mem(g_pid.load(), addr, ins, sizeof(ins))) return best;

    for (int i = 0; i < 40; ++i) {
        uint32_t in = ins[i];
        if (in == 0xD65F03C0) break;
        uint32_t op22 = in & 0xFFC00000;
        uint32_t imm12 = (in >> 10) & 0xFFF;
        uint32_t rn = (in >> 5) & 0x1F;
        uint32_t rt = in & 0x1F;
        if (rn != 0) continue;

        Decoded d;
        if (op22 == 0xB9400000) { d.off = imm12 * 4; d.kind = 'W'; }
        else if (op22 == 0xF9400000) { d.off = imm12 * 8; d.kind = 'X'; }
        else if (op22 == 0xBD400000) { d.off = imm12 * 4; d.kind = 'S'; }
        else if (op22 == 0xFD400000) { d.off = imm12 * 8; d.kind = 'D'; }
        else if (op22 == 0x39400000) { d.off = imm12; d.kind = 'W'; }
        else if (op22 == 0x79400000) { d.off = imm12 * 2; d.kind = 'W'; }
        else continue;

        d.direct_rt0 = (rt == 0);
        if (d.direct_rt0) { best = d; break; }
        if (fallback.off < 0) fallback = d;
    }
    return best.off >= 0 ? best : fallback;
}

double read_max_hp(int pid, uintptr_t lp) {
    if (pid < 0 || lp < 0x10000 || g_max_hp_off < 0) return 200.0;
    uintptr_t addr = lp + g_max_hp_off;
    if (g_max_hp_kind == 'S') { float f = 200.0f; if (read_mem(pid, addr, &f, 4) && std::isfinite(f) && f > 1 && f < 10000) return f; }
    if (g_max_hp_kind == 'D') { double d = 200.0; if (read_mem(pid, addr, &d, 8) && std::isfinite(d) && d > 1 && d < 10000) return d; }
    if (g_max_hp_kind == 'W') { int32_t i = 200; if (read_mem(pid, addr, &i, 4) && i > 1 && i < 10000) return i; }
    if (g_max_hp_kind == 'X') { int64_t x = 200; if (read_mem(pid, addr, &x, 8) && x > 1 && x < 10000) return x; }
    return 200.0;
}

bool check_player(int pid, uintptr_t addr, FoundPlayer& out) {
    uint32_t team = 0;
    if (!read_mem(pid, addr + g_off.player_team_mode_id, &team, 4)) return false;
    if (team > 64) return false;

    uintptr_t nick = 0;
    if (!read_mem(pid, addr + g_off.player_original_nick_name, &nick, 8)) return false;
    if (!plausible_ptr(nick)) return false;

    std::string name;
    if (!read_string(nick, name)) return false;

    uintptr_t cam = 0, fol = 0, av = 0;
    read_mem(pid, addr + g_off.player_main_camera_transform, &cam, 8);
    read_mem(pid, addr + g_off.player_follow_camera, &fol, 8);
    read_mem(pid, addr + g_off.player_avatar_manager, &av, 8);

    int good = (plausible_ptr(cam) ? 1 : 0) +
               (plausible_ptr(fol) ? 1 : 0) +
               (plausible_ptr(av) ? 1 : 0);
    if (good < 1) return false;

    out = {addr, nick, plausible_ptr(cam) ? cam : 0, name};
    return true;
}

void scan_players() {
    int pid = g_pid.load();
    if (pid < 0) return;
    std::vector<FoundPlayer> found;
    std::set<uintptr_t> seen;
    g_scan_truncated = false;

    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/maps", pid);
    FILE* f = fopen(p, "r");
    if (!f) return;

    constexpr size_t kChunk = 64 * 1024;
    constexpr size_t kNeed = 0x800;
    std::vector<uint8_t> buf(kChunk + kNeed);
    uint64_t scanned = 0;
    constexpr uint64_t kScanCap = 2048ULL * 1024 * 1024;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        uintptr_t rs = 0, re = 0;
        char perms[8] = {}, name[256] = {};
        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
        if (perms[0] != 'r' || perms[1] != 'w') continue;
        if (strstr(name, ".so") || strstr(name, ".dex")) continue;
        if (re - rs < kNeed) continue;

        for (uintptr_t a = rs; a + kNeed <= re; a += kChunk) {
            if (scanned >= kScanCap) {
                g_scan_truncated = true;
                break;
            }
            size_t n = std::min(buf.size(), static_cast<size_t>(re - a));
            if (n < kNeed) break;
            if (!read_mem(pid, a, buf.data(), n)) continue;
            scanned += n;

            for (size_t i = 0; i + kNeed <= n; i += 8) {
                uint32_t team_buf = 0;
                memcpy(&team_buf, buf.data() + i + g_off.player_team_mode_id, 4);
                if (team_buf > 64) continue;

                uintptr_t nick_buf = 0;
                memcpy(&nick_buf, buf.data() + i + g_off.player_original_nick_name, 8);
                if (!plausible_ptr(nick_buf)) continue;

                FoundPlayer fp;
                if (!check_player(pid, a + i, fp)) continue;
                if (seen.insert(fp.addr).second) {
                    found.push_back(std::move(fp));
                    if (found.size() >= 64) break;
                }
            }
            if (found.size() >= 64) break;
        }
        if (found.size() >= 64) break;
    }
    fclose(f);
    std::lock_guard<std::mutex> lk(g_players_mu);
    g_players = std::move(found);
}

std::string auto_resolve() {
    std::ostringstream o;
    auto hp = decode_getter(MethodRva::Player_get_CurHP);
    g_cur_hp_off = hp.off;
    g_cur_hp_kind = hp.kind;
    if (hp.off >= 0) g_off.player_cur_hp = static_cast<uint64_t>(hp.off);

    auto mhp = decode_getter(MethodRva::Player_get_MaxHP);
    g_max_hp_off = mhp.off;
    g_max_hp_kind = mhp.kind;
    if (mhp.off >= 0) g_off.player_max_hp = static_cast<uint64_t>(mhp.off);

    o << "RESOLVE curHP=";
    if (hp.off >= 0) o << hexv(static_cast<uintptr_t>(hp.off)) << " (" << hp.kind << (hp.direct_rt0 ? ",rt0" : ",rt?") << ")";
    else o << "UNKNOWN";
    o << " maxHP=";
    if (mhp.off >= 0) o << hexv(static_cast<uintptr_t>(mhp.off)) << " (" << mhp.kind << (mhp.direct_rt0 ? ",rt0" : ",rt?") << ")";
    else o << "UNKNOWN";
    return o.str();
}

bool read_vec3(uintptr_t addr, float out[3]) {
    if (!read_mem(g_pid.load(), addr, out, 12)) return false;
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

bool get_transform_pos(uintptr_t tf, float out[3]) {
    if (!plausible_ptr(tf)) return false;
    if (!read_vec3(tf + static_cast<uintptr_t>(g_off.transform_pos_offset), out)) return false;
    float m = std::fabs(out[0]) + std::fabs(out[1]) + std::fabs(out[2]);
    return m > 0.001f && m < 1e8f;
}

bool get_cam_pos(uintptr_t lp, float out[3]) {
    uintptr_t cam_tf = 0;
    if (!rd(lp + g_off.player_main_camera_transform, cam_tf) || !plausible_ptr(cam_tf)) return false;
    return get_transform_pos(cam_tf, out);
}

bool get_player_pos(uintptr_t player, float out[3]) {
    uintptr_t tf = 0;
    if (!rd(player + g_off.entity_cached_transform, tf) || !plausible_ptr(tf)) return false;
    return get_transform_pos(tf, out);
}

bool quat_plausible(uintptr_t lp, float q[4]) {
    if (!read_mem(g_pid.load(), lp + g_off.player_aim_quat, q, 16)) return false;
    for (int i = 0; i < 4; ++i) {
        if (!std::isfinite(q[i]) || std::fabs(q[i]) > 1.05f) return false;
    }
    float n = q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3];
    return n > 0.85f && n < 1.15f;
}

std::string aim_test() {
    uintptr_t lp = g_local_player.load();
    if (!lp) return "ERR sem_local (selecione o jogador na CONFIG)";
    float cam[3];
    if (!get_cam_pos(lp, cam)) return "ERR camera_pos (offset candidato 0x460/0x38 nao validou)";

    float best_yaw = 0, best_pitch = 0, best_dist = 1e9f;
    std::string best_nick;
    std::lock_guard<std::mutex> lk(g_players_mu);
    for (auto& p : g_players) {
        if (p.addr == lp) continue;
        float tgt[3];
        if (!get_player_pos(p.addr, tgt)) continue;
        float dx = tgt[0] - cam[0];
        float dz = tgt[2] - cam[2];
        float horiz = sqrtf(dx * dx + dz * dz);
        if (horiz < 0.5f || horiz > 500.f) continue;
        if (horiz < best_dist) {
            float dy = (tgt[1] + 1.35f) - cam[1];
            best_yaw = atan2f(dx, dz);
            best_pitch = -atan2f(dy, horiz);
            best_dist = horiz;
            best_nick = p.nick;
        }
    }
    if (best_nick.empty()) return "ERR nenhum_alvo_com_posicao (transform 0x58/0x38 nao validou)";

    std::ostringstream o;
    o << "AIMTEST alvo=\"" << best_nick << "\" dist=" << best_dist
      << " yaw=" << best_yaw << " pitch=" << best_pitch;

    float curq[4];
    if (g_off.player_aim_quat == UNKNOWN) {
        o << " write=SKIP (aim_quat UNKNOWN)";
        return o.str();
    }
    if (!quat_plausible(lp, curq)) {
        o << " write=SKIP (quat candidato 0x" << std::hex << g_off.player_aim_quat << " nao parece quaternion)";
        return o.str();
    }

    float cy = cosf(best_yaw * 0.5f), sy = sinf(best_yaw * 0.5f);
    float cp = cosf(best_pitch * 0.5f), sp = sinf(best_pitch * 0.5f);
    float q[4] = { cy * sp, sy * cp, -sy * sp, cy * cp };
    bool ok = write_mem(g_pid.load(), lp + g_off.player_aim_quat, q, 16);
    o << " write=" << (ok ? "OK" : "ERR_falha_escrita");
    return o.str();
}

std::string esp_test() {
    uintptr_t lp = g_local_player.load();
    if (!lp) return "ERR sem_local";
    float cam[3];
    if (!get_cam_pos(lp, cam)) return "ERR camera_pos";

    std::ostringstream o;
    std::vector<std::string> pts;
    std::lock_guard<std::mutex> lk(g_players_mu);
    for (auto& p : g_players) {
        if (p.addr == lp) continue;
        float tgt[3];
        if (!get_player_pos(p.addr, tgt)) continue;
        float dx = tgt[0] - cam[0];
        float dz = tgt[2] - cam[2];
        float dist = sqrtf(dx * dx + dz * dz);
        if (dist > 150.f) continue;
        std::ostringstream s;
        s << dx << " " << dz << " " << dist;
        pts.push_back(s.str());
        if (pts.size() >= 15) break;
    }
    if (pts.empty()) return "ERR nenhum_alvo_com_posicao";
    o << "ESP " << pts.size();
    for (auto& s : pts) o << " " << s;
    return o.str();
}

std::string attach() {
    int pid = find_pid(kPackage);
    if (pid < 0) return "ERR jogo_nao_encontrado";
    uintptr_t base = 0;
    size_t size = 0;
    if (!find_module(pid, "libil2cpp.so", base, size)) return "ERR libil2cpp_nao_encontrado";
    g_pid = pid;
    g_base = base;
    g_size = size;
    Elf64_Ehdr eh{};
    if (!read_mem(pid, base, &eh, sizeof(eh)) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0)
        return "ERR cabecalho_elf_invalido";

    scan_players();
    std::string res = auto_resolve();
    size_t cnt;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        cnt = g_players.size();
    }
    std::ostringstream o;
    o << "OK pid=" << pid << " players=" << cnt << " | " << res;
    return o.str();
}

std::string status() {
    int pid = g_pid.load();
    if (pid < 0) return "STATUS desconectado";
    size_t cnt;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        cnt = g_players.size();
    }
    std::ostringstream o;
    o << "STATUS players=" << cnt
      << " local=" << hexv(g_local_player.load())
      << " curHP=" << (g_cur_hp_off >= 0 ? hexv(static_cast<uintptr_t>(g_cur_hp_off)) : "UNKNOWN");
    return o.str();
}

std::string probe() {
    std::vector<FoundPlayer> copy;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        copy = g_players;
    }
    std::ostringstream o;
    o << "PROBE players=" << copy.size();
    for (size_t i = 0; i < copy.size() && i < 10; ++i) {
        const auto& p = copy[i];
        o << " [" << i << "]=" << hexv(p.addr) << " nome=\"" << p.nick << "\"";
    }
    return o.str();
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;

    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "RESCAN" || cmd == "FIND") {
        scan_players();
        return probe();
    }
    if (cmd == "STATUS") return status();
    if (cmd == "PROBE") return probe();
    if (cmd == "RESOLVE") return auto_resolve();
    if (cmd == "AIMTEST") return aim_test();
    if (cmd == "ESP") return esp_test();
    if (cmd == "SNAP") return "LOCKED snap";

    if (cmd == "LOCAL") {
        std::string a;
        in >> a;
        if (a.empty()) return "ERR uso: LOCAL <addr|index>";
        uintptr_t target = 0;
        std::string nm;
        {
            std::lock_guard<std::mutex> lk(g_players_mu);
            if (a.rfind("0x", 0) == 0) {
                target = strtoull(a.c_str(), nullptr, 0);
            } else {
                int idx = atoi(a.c_str());
                if (idx >= 0 && idx < static_cast<int>(g_players.size())) {
                    target = g_players[idx].addr;
                    nm = g_players[idx].nick;
                }
            }
        }
        if (!plausible_ptr(target)) return "ERR local_invalido";
        g_local_player = target;
        return "OK local=" + hexv(target) + (nm.empty() ? "" : " nome=\"" + nm + "\"");
    }

    if (cmd == "HEAL") {
        uintptr_t lp = g_local_player.load();
        if (!lp || g_cur_hp_off < 0) return "ERR sem_local_ou_curhp";
        if (g_cur_hp_kind != 'W' && g_cur_hp_kind != 'S' && g_cur_hp_kind != 'D')
            return "ERR tipo_hp_nao_suportado";
        double m = read_max_hp(g_pid.load(), lp);
        bool ok = write_mem(g_pid.load(), lp + g_cur_hp_off, &m, 8);
        if (!ok && g_cur_hp_kind == 'S') {
            float f = static_cast<float>(m);
            ok = write_mem(g_pid.load(), lp + g_cur_hp_off, &f, 4);
        } else if (!ok && g_cur_hp_kind == 'W') {
            int32_t i = static_cast<int32_t>(m);
            ok = write_mem(g_pid.load(), lp + g_cur_hp_off, &i, 4);
        }
        return ok ? "OK heal" : "ERR falha_escrita";
    }

    if (cmd == "SET") {
        std::string id;
        int v = 0;
        in >> id >> v;
        return "LOCKED " + id;
    }

    if (cmd == "SETF") {
        std::string id;
        float v = 0;
        in >> id >> v;
        return "OK " + id;
    }

    if (cmd == "SKIN") return "LOCKED skin_changer";
    return "ERR comando_desconhecido";
}

void serve_client(int fd) {
    FILE* in = fdopen(fd, "r");
    if (!in) { close(fd); return; }
    char buf[512];
    while (fgets(buf, sizeof(buf), in)) {
        std::string l(buf);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        std::string out = handle(l) + "\n";
        write(fd, out.data(), out.size());
    }
    fclose(in);
}

void auto_thread() {
    for (;;) {
        int pid = g_pid.load();
        if (pid < 0) {
            int p = find_pid(kPackage);
            if (p >= 0) {
                uintptr_t base = 0;
                size_t size = 0;
                if (find_module(p, "libil2cpp.so", base, size)) {
                    g_pid = p;
                    g_base = base;
                    g_size = size;
                    scan_players();
                    auto_resolve();
                }
            }
            sleep(2);
            continue;
        }

        char pp[32];
        snprintf(pp, sizeof(pp), "/proc/%d", pid);
        if (access(pp, F_OK) != 0) {
            g_pid = -1;
            g_local_player = 0;
            std::lock_guard<std::mutex> lk(g_players_mu);
            g_players.clear();
            sleep(1);
            continue;
        }

        size_t cnt;
        {
            std::lock_guard<std::mutex> lk(g_players_mu);
            cnt = g_players.size();
        }
        if (cnt == 0) scan_players();
        sleep(5);
    }
}

} // namespace

int main() {
    std::thread(auto_thread).detach();
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return 1;
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kPort);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return 1;
    listen(srv, 8);
    for (;;) {
        int c = accept(srv, nullptr, nullptr);
        if (c < 0) continue;
        std::thread(serve_client, c).detach();
    }
}
