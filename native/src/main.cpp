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
    uintptr_t uma = 0;
    std::string nick;
    bool is_local = false;
    bool is_team = false;
    bool has_pos = false;
    float pos[3] = {0, 0, 0};
};

struct UmaInfo {
    uintptr_t addr = 0;
    uint8_t is_local = 0;
    uint8_t is_team = 0;
};

std::atomic<int> g_pid{-1};
std::atomic<uintptr_t> g_base{0};
std::atomic<size_t> g_size{0};
std::atomic<uintptr_t> g_local_player{0};
std::atomic<bool> g_aim_on{false};
std::atomic<int> g_aim_part{1};

std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;

std::atomic<int> g_pos_mode{0}; // 1 = Transform nativo, 2 = Vector3 direto
std::atomic<uint64_t> g_pos_off{0};

float g_backup_quat[4] = {};
std::atomic<bool> g_has_backup{false};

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

bool read_nick_string(uintptr_t s, std::string& out) {
    out.clear();
    if (!plausible_ptr(s)) return false;
    int32_t len = 0;
    if (!rd(s + g_off.string_length, len)) return false;
    if (len < 2 || len > 20) return false;
    std::u16string w(len, u'\0');
    if (!read_mem(g_pid.load(), s + g_off.string_chars, w.data(), len * 2)) return false;

    int valid_units = 0, ascii_alnum = 0;
    for (char16_t c : w) {
        if (c == 0) break;
        if (c < 0x20) return false;
        valid_units++;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) ascii_alnum++;
        if (c >= 0x20 && c <= 0x7e) out += static_cast<char>(c);
        else out += '?';
    }
    if (valid_units < 2) return false;
    if (ascii_alnum == 0) {
        bool has_cjk = false;
        for (char16_t c : w) if (c >= 0x4e00 && c <= 0x9fff) has_cjk = true;
        if (!has_cjk) return false;
    }
    return true;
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

bool skip_region(const char* name) {
    if (!name || !*name) return false;
    static const char* bad[] = {".so", ".dex", ".art", ".oat", ".vdex", ".jar", ".apk", "/data/app", "/system", "/vendor"};
    for (auto b : bad) if (strstr(name, b)) return true;
    return false;
}

bool valid_vec3(const float v[3], bool allow_zero) {
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
    float m = std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]);
    if (m > 50000.0f) return false;
    if (!allow_zero && m < 0.01f) return false;
    return true;
}

bool read_native_pos(uintptr_t tf, float out[3]) {
    if (!plausible_ptr(tf)) return false;
    uintptr_t native = 0;
    if (!rd(tf + 0x10, native) || !plausible_ptr(native)) return false;
    float v[3];
    if (!read_mem(g_pid.load(), native + 0x48, v, 12)) return false;
    if (!valid_vec3(v, false)) return false;
    out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
    return true;
}

bool get_camera_pos(uintptr_t lp, float out[3]) {
    uintptr_t cam_tf = 0;
    if (rd(lp + g_off.player_main_camera_transform, cam_tf) && read_native_pos(cam_tf, out)) return true;
    return false;
}

bool valid_uma(int pid, uintptr_t addr, uint8_t& is_local, uint8_t& is_team) {
    if (!plausible_ptr(addr)) return false;
    uint8_t flags[2] = {};
    if (!read_mem(pid, addr + g_off.uma_is_local_player, flags, 2)) return false;
    if (flags[0] > 1 || flags[1] > 1) return false;

    uint32_t avatar_id = 0;
    if (!read_mem(pid, addr + 0x30, &avatar_id, 4) || avatar_id == 0) return false;

    float h = 0.0f, r = 0.0f;
    if (!read_mem(pid, addr + 0x140, &h, 4) || !(h > 0.5f && h < 3.0f)) return false;
    if (!read_mem(pid, addr + 0x144, &r, 4) || !(r > 0.05f && r < 1.5f)) return false;

    uintptr_t p1 = 0, p2 = 0;
    read_mem(pid, addr + 0x20, &p1, 8);
    read_mem(pid, addr + 0x120, &p2, 8);
    if (!plausible_ptr(p1) && !plausible_ptr(p2)) return false;

    is_local = flags[0];
    is_team = flags[1];
    return true;
}

void calibrate_pos(uintptr_t lp) {
    float cam[3];
    if (!get_camera_pos(lp, cam)) return;

    int best_mode = 0;
    uint64_t best_off = 0;
    float best_dist = 1e9f;

    const uint64_t tf_cands[] = {0x58, 0x780, 0xb88, 0x1a08};
    for (uint64_t off : tf_cands) {
        uintptr_t tf = 0;
        if (!rd(lp + off, tf)) continue;
        float p[3];
        if (!read_native_pos(tf, p)) continue;
        float dx = p[0] - cam[0], dy = p[1] - cam[1], dz = p[2] - cam[2];
        float d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (d > 0.05f && d < 30.0f && d < best_dist) {
            best_dist = d; best_mode = 1; best_off = off;
        }
    }

        const uint64_t vec_cands[] = {
        0x110, 0x15c, 0x398, 0x3bc, 0x944, 0x950,
        0x1c48, 0x1c54, 0x1c60, 0x1528, 0x1534, 0x1540,
        0x154c, 0x155c, 0x1574, 0x1770, 0x177c, 0x17b4,
        0x17c8, 0x1b28, 0x1ba0, 0x1bb4, 0xbe4, 0x868, 0xa58
    };
    for (uint64_t off : vec_cands) {
        float p[3];
        if (!read_mem(g_pid.load(), lp + off, p, 12)) continue;
        if (!valid_vec3(p, false)) continue;
        float dx = p[0] - cam[0], dy = p[1] - cam[1], dz = p[2] - cam[2];
        float d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (d > 0.05f && d < 30.0f && d < best_dist) {
            best_dist = d; best_mode = 2; best_off = off;
        }
    }

    if (best_mode != 0) {
        g_pos_mode = best_mode;
        g_pos_off = best_off;
    }
}

bool get_player_pos(uintptr_t player, float out[3]) {
    int mode = g_pos_mode.load();
    uint64_t off = g_pos_off.load();
    if (mode == 1) {
        uintptr_t tf = 0;
        if (!rd(player + off, tf)) return false;
        return read_native_pos(tf, out);
    }
    if (mode == 2) {
        float v[3];
        if (!read_mem(g_pid.load(), player + off, v, 12)) return false;
        if (!valid_vec3(v, false)) return false;
        out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
        return true;
    }
    return false;
}

void scan_all_and_calibrate() {
    int pid = g_pid.load();
    if (pid < 0) return;

    std::vector<UmaInfo> umas;
    std::set<uintptr_t> uma_seen;

    // Passo 1: achar UMAData válidos pela altura/raio do personagem
    {
        char p[64];
        snprintf(p, sizeof(p), "/proc/%d/maps", pid);
        FILE* f = fopen(p, "r");
        if (f) {
            constexpr size_t kChunk = 256 * 1024;
            constexpr size_t kNeed = 0x150;
            std::vector<uint8_t> buf(kChunk + kNeed);
            uint64_t scanned = 0;
            constexpr uint64_t kCap = 900ULL * 1024 * 1024;
            char line[512];
            while (fgets(line, sizeof(line), f)) {
                uintptr_t rs = 0, re = 0;
                char perms[8] = {}, name[256] = {};
                if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
                if (perms[0] != 'r' || perms[1] != 'w') continue;
                if (skip_region(name)) continue;
                if (re - rs < kNeed) continue;

                for (uintptr_t a = rs; a + kNeed <= re; a += kChunk) {
                    if (scanned >= kCap) break;
                    size_t n = std::min(buf.size(), static_cast<size_t>(re - a));
                    if (n < kNeed) break;
                    if (!read_mem(pid, a, buf.data(), n)) continue;
                    scanned += n;

                    size_t limit = std::min(kChunk, n - kNeed);
                    for (size_t i = 0; i <= limit; i += 8) {
                        uint8_t lf = buf[i + g_off.uma_is_local_player];
                        uint8_t tf = buf[i + g_off.uma_is_teammate];
                        if (lf > 1 || tf > 1) continue;

                        uint32_t aid = 0;
                        memcpy(&aid, buf.data() + i + 0x30, 4);
                        if (aid == 0) continue;

                        float h = 0, r = 0;
                        memcpy(&h, buf.data() + i + 0x140, 4);
                        if (!(h > 0.5f && h < 3.0f)) continue;
                        memcpy(&r, buf.data() + i + 0x144, 4);
                        if (!(r > 0.05f && r < 1.5f)) continue;

                        uintptr_t p1 = 0, p2 = 0;
                        memcpy(&p1, buf.data() + i + 0x20, 8);
                        memcpy(&p2, buf.data() + i + 0x120, 8);
                        if (!plausible_ptr(p1) && !plausible_ptr(p2)) continue;

                        uintptr_t addr = a + i;
                        if (uma_seen.insert(addr).second) {
                            umas.push_back({addr, lf, tf});
                            if (umas.size() >= 512) break;
                        }
                    }
                    if (umas.size() >= 512) break;
                }
                if (umas.size() >= 512) break;
            }
            fclose(f);
        }
    }

    std::vector<FoundPlayer> found;

    if (!umas.empty()) {
        std::vector<uintptr_t> uma_addrs;
        uma_addrs.reserve(umas.size());
        for (auto& u : umas) uma_addrs.push_back(u.addr);
        std::sort(uma_addrs.begin(), uma_addrs.end());
        uintptr_t min_u = uma_addrs.front(), max_u = uma_addrs.back();

        // Passo 2: achar o Player cujo campo +0xB8 aponta para um UMAData válido
        char p[64];
        snprintf(p, sizeof(p), "/proc/%d/maps", pid);
        FILE* f = fopen(p, "r");
        if (f) {
            constexpr size_t kChunk = 256 * 1024;
            std::vector<uint8_t> buf(kChunk);
            uint64_t scanned = 0;
            constexpr uint64_t kCap = 900ULL * 1024 * 1024;
            std::set<uintptr_t> seen_players;
            char line[512];
            while (fgets(line, sizeof(line), f)) {
                uintptr_t rs = 0, re = 0;
                char perms[8] = {}, name[256] = {};
                if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
                if (perms[0] != 'r' || perms[1] != 'w') continue;
                if (skip_region(name)) continue;
                if (re - rs < 16) continue;

                for (uintptr_t a = rs; a + 8 <= re; a += kChunk) {
                    if (scanned >= kCap) break;
                    size_t n = std::min(kChunk, static_cast<size_t>(re - a));
                    if (n < 8) break;
                    if (!read_mem(pid, a, buf.data(), n)) continue;
                    scanned += n;

                    for (size_t i = 0; i + 8 <= n; i += 8) {
                        uint64_t v = 0;
                        memcpy(&v, buf.data() + i, 8);
                        if (v < min_u || v > max_u) continue;
                        if (!std::binary_search(uma_addrs.begin(), uma_addrs.end(), static_cast<uintptr_t>(v))) continue;

                        uintptr_t field_addr = a + i;
                        if (field_addr < g_off.player_umadata) continue;
                        uintptr_t player = field_addr - g_off.player_umadata;
                        if (!plausible_ptr(player) || seen_players.count(player)) continue;

                        uintptr_t check_uma = 0;
                        if (!read_mem(pid, player + g_off.player_umadata, &check_uma, 8) || check_uma != v) continue;

                        uintptr_t nick_ptr = 0;
                        if (!read_mem(pid, player + g_off.player_original_nick_name, &nick_ptr, 8)) continue;
                        if (!plausible_ptr(nick_ptr)) continue;

                        std::string nick;
                        if (!read_nick_string(nick_ptr, nick)) continue;

                        uint32_t team_mode = 0;
                        if (read_mem(pid, player + g_off.player_team_mode_id, &team_mode, 4) && team_mode > 200) continue;

                        uint8_t is_l = 0, is_t = 0;
                        for (auto& u : umas) {
                            if (u.addr == static_cast<uintptr_t>(v)) { is_l = u.is_local; is_t = u.is_team; break; }
                        }

                        FoundPlayer fp;
                        fp.addr = player;
                        fp.uma = static_cast<uintptr_t>(v);
                        fp.nick = nick;
                        fp.is_local = (is_l == 1);
                        fp.is_team = (is_t == 1);
                        fp.has_pos = false;

                        seen_players.insert(player);
                        found.push_back(std::move(fp));
                        if (found.size() >= 64) break;
                    }
                    if (found.size() >= 64) break;
                }
                if (found.size() >= 64) break;
            }
            fclose(f);
        }
    }

    uintptr_t local = 0;
    for (auto& fp : found) if (fp.is_local) { local = fp.addr; break; }

    if (local) {
        calibrate_pos(local);
        for (auto& fp : found) fp.has_pos = get_player_pos(fp.addr, fp.pos);
    }

    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        g_players = std::move(found);
    }
    g_local_player = local;
}

std::string status_str() {
    std::lock_guard<std::mutex> lk(g_players_mu);
    std::ostringstream o;
    o << "OK players=" << g_players.size();
    uintptr_t lp = g_local_player.load();
    if (!lp) {
        o << " local=none";
    } else {
        o << " local=found";
        for (auto& p : g_players) {
            if (p.addr == lp) {
                std::string n = p.nick;
                if (n.size() > 14) n = n.substr(0, 14);
                o << " nick=\"" << n << "\" pos=" << (p.has_pos ? "ok" : "no")
                  << " mode=" << (g_pos_mode.load() == 1 ? "tf" : (g_pos_mode.load() == 2 ? "vec" : "none"))
                  << " off=" << hexv(g_pos_off.load());
                break;
            }
        }
    }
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
    return "OK pid=" + std::to_string(pid);
}

std::string aim_on() {
    uintptr_t lp = g_local_player.load();
    if (!lp) return "ERR sem_local";
    if (g_pos_mode.load() == 0) return "ERR pos_nao_calibrada";
    float curq[4];
    if (read_mem(g_pid.load(), lp + g_off.player_aim_quat, curq, 16)) {
        memcpy(g_backup_quat, curq, 16);
        g_has_backup = true;
    }
    g_aim_on = true;
    return "OK AIM ON";
}

std::string aim_off() {
    g_aim_on = false;
    uintptr_t lp = g_local_player.load();
    if (g_has_backup && lp) {
        write_mem(g_pid.load(), lp + g_off.player_aim_quat, g_backup_quat, 16);
        g_has_backup = false;
    }
    return "OK AIM OFF";
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "RESCAN") {
        scan_all_and_calibrate();
        return status_str();
    }
    if (cmd == "AIMON") return aim_on();
    if (cmd == "AIMOFF") return aim_off();
    if (cmd == "ESP") {
        std::lock_guard<std::mutex> lk(g_players_mu);
        int enemies = 0;
        for (auto& p : g_players) {
            if (p.addr == g_local_player.load() || p.is_team || !p.has_pos) continue;
            enemies++;
        }
        return "OK ESP enemies=" + std::to_string(enemies) + " total=" + std::to_string(g_players.size());
    }
    if (cmd == "STATUS") return status_str();
    if (cmd == "SETPART") {
        int v = 0; in >> v;
        g_aim_part = v ? 1 : 0;
        return "OK part";
    }
    return "ERR comando_desconhecido";
}

void aim_loop() {
    for (;;) {
        if (g_aim_on && g_pid > 0) {
            uintptr_t lp = g_local_player.load();
            if (lp) {
                float cam[3];
                if (get_camera_pos(lp, cam)) {
                    std::vector<FoundPlayer> copy;
                    {
                        std::lock_guard<std::mutex> lk(g_players_mu);
                        copy = g_players;
                    }
                    float best_yaw = 0, best_pitch = 0, best_d = 1e9f;
                    bool found = false;
                    int part = g_aim_part.load();
                    for (auto& p : copy) {
                        if (p.addr == lp || p.is_team || !p.has_pos) continue;
                        float dx = p.pos[0] - cam[0];
                        float dz = p.pos[2] - cam[2];
                        float d = sqrtf(dx*dx + dz*dz);
                        if (d < 0.5f || d > 300.f) continue;
                        if (d < best_d) {
                            float h = part ? 1.65f : 1.15f;
                            float dy = (p.pos[1] + h) - cam[1];
                            best_yaw = atan2f(dx, dz);
                            best_pitch = -atan2f(dy, d);
                            best_d = d;
                            found = true;
                        }
                    }
                    if (found && std::isfinite(best_yaw) && std::isfinite(best_pitch)) {
                        float cy = cosf(best_yaw * 0.5f), sy = sinf(best_yaw * 0.5f);
                        float cp = cosf(best_pitch * 0.5f), sp = sinf(best_pitch * 0.5f);
                        float q[4] = { cy * sp, sy * cp, -sy * sp, cy * cp };
                        write_mem(g_pid.load(), lp + g_off.player_aim_quat, q, 16);
                    }
                }
            }
        }
        usleep(30000);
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
