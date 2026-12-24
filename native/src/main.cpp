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
#include <map>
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
    uintptr_t uma = 0;
    uintptr_t nick_ptr = 0;
    std::string nick;
    bool is_local = false;
    bool is_team = false;
    float pos[3] = {0, 0, 0};
    bool has_pos = false;
};

std::atomic<int> g_pid{-1};
std::atomic<uintptr_t> g_base{0};
std::atomic<size_t> g_size{0};
std::atomic<uintptr_t> g_local_player{0};
std::atomic<bool> g_aim_on{false};
std::atomic<int> g_aim_target_part{0}; // 0 = peito, 1 = cabeça
std::atomic<float> g_fov{165.0f};

std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;
std::mutex g_backup_mu;
std::map<uintptr_t, float> g_backup_quat; // addr -> 4 floats guardados em array
float g_backup_quat_data[4] = {};
bool g_has_backup = false;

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
    int good = 0;
    for (char16_t c : w) {
        if (c >= 0x20 && c <= 0x7e) {
            out += static_cast<char>(c);
            good++;
        } else if (c >= 0xa0) {
            out += '?';
            good++;
        } else if (c == 0) {
            break;
        } else {
            return false;
        }
    }
    return good >= 2;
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
};

Decoded decode_getter(uint64_t rva) {
    Decoded d;
    if (g_pid < 0 || g_base == 0) return d;
    uintptr_t addr = g_base.load() + rva;
    uint32_t ins[40] = {};
    if (!read_mem(g_pid.load(), addr, ins, sizeof(ins))) return d;
    for (int i = 0; i < 40; ++i) {
        uint32_t in = ins[i];
        if (in == 0xD65F03C0) break;
        uint32_t op22 = in & 0xFFC00000;
        uint32_t imm12 = (in >> 10) & 0xFFF;
        uint32_t rn = (in >> 5) & 0x1F;
        uint32_t rt = in & 0x1F;
        if (rn != 0 || rt != 0) continue;
        if (op22 == 0xB9400000) { d.off = imm12 * 4; d.kind = 'W'; return d; }
        if (op22 == 0xF9400000) { d.off = imm12 * 8; d.kind = 'X'; return d; }
        if (op22 == 0xBD400000) { d.off = imm12 * 4; d.kind = 'S'; return d; }
        if (op22 == 0xFD400000) { d.off = imm12 * 8; d.kind = 'D'; return d; }
    }
    return d;
}

bool read_vec3(uintptr_t addr, float out[3]) {
    if (!read_mem(g_pid.load(), addr, out, 12)) return false;
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

bool valid_pos(float p[3]) {
    float m = std::fabs(p[0]) + std::fabs(p[1]) + std::fabs(p[2]);
    return m > 0.05f && m < 30000.0f;
}

bool read_transform_pos(uintptr_t tf) {
    if (!plausible_ptr(tf)) return false;
    uintptr_t native = 0;
    if (!rd(tf + g_off.native_transform_cached_ptr, native) || !plausible_ptr(native)) return false;
    const uint64_t cands[] = {0x38, 0x40, 0x48, 0x50, 0x90, 0xa0, 0x80};
    float v[3];
    for (uint64_t off : cands) {
        if (read_vec3(native + off, v) && valid_pos(v)) return true;
    }
    return false;
}

bool get_player_pos(uintptr_t player, float out[3]) {
    const uint64_t vec_cands[] = {g_off.player_pos_vec3_a, g_off.player_pos_vec3_b, 0x398};
    for (uint64_t off : vec_cands) {
        if (read_vec3(player + off, out) && valid_pos(out)) return true;
    }
    const uint64_t tf_cands[] = {g_off.player_transform_a, g_off.player_transform_b, g_off.player_transform_c};
    for (uint64_t off : tf_cands) {
        uintptr_t tf = 0;
        if (rd(player + off, tf) && read_transform_pos(tf)) return true;
    }
    return false;
}

bool check_player(int pid, uintptr_t addr, FoundPlayer& out) {
    uintptr_t uma = 0;
    if (!read_mem(pid, addr + g_off.player_umadata, &uma, 8) || !plausible_ptr(uma)) return false;

    uint8_t is_local = 0, is_team = 0;
    if (!read_mem(pid, uma + g_off.uma_is_local_player, &is_local, 1)) return false;
    read_mem(pid, uma + g_off.uma_is_teammate, &is_team, 1);
    if (is_local > 1 || is_team > 1) return false;

    uintptr_t nick = 0;
    if (!read_mem(pid, addr + g_off.player_original_nick_name, &nick, 8) || !plausible_ptr(nick)) return false;
    std::string name;
    if (!read_string(nick, name)) return false;

    uintptr_t av = 0;
    read_mem(pid, addr + g_off.player_avatar_manager, &av, 8);
    if (!plausible_ptr(av)) return false;

    out.addr = addr;
    out.uma = uma;
    out.nick_ptr = nick;
    out.nick = name;
    out.is_local = (is_local == 1);
    out.is_team = (is_team == 1);
    out.has_pos = get_player_pos(addr, out.pos);
    return true;
}

void scan_players() {
    int pid = g_pid.load();
    if (pid < 0) return;
    std::vector<FoundPlayer> found;
    std::set<uintptr_t> seen;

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
            if (scanned >= kScanCap) break;
            size_t n = std::min(buf.size(), static_cast<size_t>(re - a));
            if (n < kNeed) break;
            if (!read_mem(pid, a, buf.data(), n)) continue;
            scanned += n;

            for (size_t i = 0; i + kNeed <= n; i += 8) {
                uintptr_t uma = 0;
                memcpy(&uma, buf.data() + i + g_off.player_umadata, 8);
                if (!plausible_ptr(uma)) continue;

                FoundPlayer fp;
                if (!check_player(pid, a + i, fp)) continue;
                if (seen.insert(fp.addr).second) {
                    if (fp.is_local) g_local_player = fp.addr;
                    found.push_back(std::move(fp));
                    if (found.size() >= 32) break;
                }
            }
            if (found.size() >= 32) break;
        }
        if (found.size() >= 32) break;
    }
    fclose(f);
    std::lock_guard<std::mutex> lk(g_players_mu);
    g_players = std::move(found);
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
    scan_players();
    size_t cnt;
    uintptr_t lp = g_local_player.load();
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        cnt = g_players.size();
    }
    std::ostringstream o;
    o << "OK pid=" << pid << " players=" << cnt;
    if (lp) {
        std::lock_guard<std::mutex> lk(g_players_mu);
        for (auto& pl : g_players) {
            if (pl.addr == lp) {
                o << " local=\"" << pl.nick << "\" pos=" << (pl.has_pos ? "ok" : "no");
                break;
            }
        }
    } else {
        o << " local=NONE";
    }
    return o.str();
}

std::string aim_on() {
    uintptr_t lp = g_local_player.load();
    if (!lp) return "ERR sem_local";
    float curq[4];
    if (read_mem(g_pid.load(), lp + g_off.player_aim_quat, curq, 16)) {
        memcpy(g_backup_quat_data, curq, 16);
        g_has_backup = true;
    }
    g_aim_on = true;
    return "OK AIM ON";
}

std::string aim_off() {
    g_aim_on = false;
    if (g_has_backup && g_local_player.load()) {
        write_mem(g_pid.load(), g_local_player.load() + g_off.player_aim_quat, g_backup_quat_data, 16);
        g_has_backup = false;
    }
    return "OK AIM OFF";
}

std::string esp_cmd() {
    std::vector<FoundPlayer> copy;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        copy = g_players;
    }
    std::ostringstream o;
    int n = 0;
    for (auto& p : copy) {
        if (p.addr == g_local_player.load() || p.is_team || !p.has_pos) continue;
        n++;
    }
    o << "OK ESP enemies=" << n << " total=" << copy.size();
    return o.str();
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "RESCAN") { scan_players(); return attach(); }
    if (cmd == "AIMON") return aim_on();
    if (cmd == "AIMOFF") return aim_off();
    if (cmd == "ESP") return esp_cmd();
    if (cmd == "SETPART") {
        int v = 0;
        in >> v;
        g_aim_target_part = v ? 1 : 0;
        return "OK part";
    }
    if (cmd == "SETFOV") {
        float v = 120.0f;
        in >> v;
        g_fov = v;
        return "OK fov";
    }
    if (cmd == "STATUS") {
        return g_aim_on ? "STATUS AIM ON" : "STATUS AIM OFF";
    }
    return "ERR comando_desconhecido";
}

void aim_loop() {
    for (;;) {
        if (g_aim_on && g_pid > 0) {
            uintptr_t lp = g_local_player.load();
            if (lp) {
                float cam[3];
                bool has_cam = false;
                {
                    std::lock_guard<std::mutex> lk(g_players_mu);
                    for (auto& p : g_players) {
                        if (p.addr == lp && p.has_pos) {
                            memcpy(cam, p.pos, 12);
                            has_cam = true;
                            break;
                        }
                    }
                }
                if (has_cam) {
                    float best_yaw = 0, best_pitch = 0, best_d = 1e9f;
                    bool found = false;
                    {
                        std::lock_guard<std::mutex> lk(g_players_mu);
                        for (auto& p : g_players) {
                            if (p.addr == lp || p.is_team || !p.has_pos) continue;
                            float dx = p.pos[0] - cam[0];
                            float dz = p.pos[2] - cam[2];
                            float d = sqrtf(dx*dx + dz*dz);
                            if (d < 0.5f || d > 300.f) continue;
                            if (d < best_d) {
                                float h = (g_aim_target_part.load() == 1) ? 1.6f : 1.1f;
                                float dy = (p.pos[1] + h) - cam[1];
                                best_yaw = atan2f(dx, dz);
                                best_pitch = -atan2f(dy, d);
                                best_d = d;
                                found = true;
                            }
                        }
                    }
                    if (found) {
                        float cy = cosf(best_yaw * 0.5f), sy = sinf(best_yaw * 0.5f);
                        float cp = cosf(best_pitch * 0.5f), sp = sinf(best_pitch * 0.5f);
                        float q[4] = { cy * sp, sy * cp, -sy * sp, cy * cp };
                        write_mem(g_pid.load(), lp + g_off.player_aim_quat, q, 16);
                    }
                }
            }
        }
        usleep(60000);
    }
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

} // namespace

int main() {
    std::thread(aim_loop).detach();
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
