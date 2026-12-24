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
    bool has_pos = false;
    float pos[3] = {0, 0, 0};
};

std::atomic<int> g_pid{-1};
std::atomic<uintptr_t> g_base{0};
std::atomic<size_t> g_size{0};
std::atomic<uintptr_t> g_local_player{0};
std::atomic<bool> g_aim_on{false};
std::atomic<int> g_aim_part{1};
std::atomic<float> g_fov{165.0f};
std::atomic<bool> g_scanning{false};

std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;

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

bool read_string(uintptr_t s, std::string& out) {
    out.clear();
    if (!plausible_ptr(s)) return false;
    int32_t len = 0;
    if (!rd(s + g_off.string_length, len)) return false;
    if (len < 2 || len > 24) return false;
    std::u16string w(len, u'\0');
    if (!read_mem(g_pid.load(), s + g_off.string_chars, w.data(), len * 2)) return false;

    int alnum = 0, qmark = 0, good = 0;
    for (char16_t c : w) {
        if (c == 0) break;
        if (c < 0x20) return false;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            out += static_cast<char>(c);
            alnum++;
            good++;
        } else if (c >= 0x20 && c <= 0x7e) {
            out += static_cast<char>(c);
            good++;
        } else {
            out += '?';
            qmark++;
        }
    }
    if (alnum < 1 || good < 2) return false;
    if (qmark * 2 > static_cast<int>(out.size())) return false;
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

bool skip_region_name(const char* name) {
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

bool read_transform_pos(uintptr_t tf, float out[3]) {
    if (!plausible_ptr(tf)) return false;
    uintptr_t native = 0;
    if (!rd(tf + 0x10, native) || !plausible_ptr(native)) return false;
    const uint64_t cands[] = {0x38, 0x40, 0x48, 0x50};
    float v[3];
    for (uint64_t off : cands) {
        if (read_mem(g_pid.load(), native + off, v, 12) && valid_vec3(v, false)) {
            out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
            return true;
        }
    }
    return false;
}

bool get_player_pos(uintptr_t player, float out[3]) {
    const uint64_t tf_cands[] = {0x58, 0x780, 0xb88, 0x1a08};
    for (uint64_t off : tf_cands) {
        uintptr_t tf = 0;
        if (rd(player + off, tf) && read_transform_pos(tf, out)) return true;
    }
    return false;
}

bool get_camera_pos(uintptr_t lp, float out[3]) {
    uintptr_t cam_tf = 0;
    if (rd(lp + g_off.player_main_camera_transform, cam_tf) && read_transform_pos(cam_tf, out)) return true;
    if (get_player_pos(lp, out)) { out[1] += 1.5f; return true; }
    return false;
}

struct UmaCand {
    uintptr_t uma;
    uint8_t is_local;
    uint8_t is_team;
};

void scan_anchor() {
    int pid = g_pid.load();
    if (pid < 0) return;

    std::vector<UmaCand> umas;
    std::map<uintptr_t, size_t> uma_idx;

        // Passo 1: achar UMAData válidos (flags em 0x80/0x81 e ponteiros em 0xe0/0x120/0x138)
    {
        char p[64];
        snprintf(p, sizeof(p), "/proc/%d/maps", pid);
        FILE* f = fopen(p, "r");
        if (!f) return;
        constexpr size_t kChunk = 64 * 1024;
        constexpr size_t kNeed = 0x148;
        std::vector<uint8_t> buf(kChunk + kNeed);
        uint64_t scanned = 0;
        constexpr uint64_t kCap = 1200ULL * 1024 * 1024;
        char line[512];
        while (fgets(line, sizeof(line), f)) {
            uintptr_t rs = 0, re = 0;
            char perms[8] = {}, name[256] = {};
            if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
            if (perms[0] != 'r' || perms[1] != 'w') continue;
            if (skip_region_name(name)) continue;
            if (re - rs < kNeed) continue;

            for (uintptr_t a = rs; a + kNeed <= re; a += kChunk) {
                if (scanned >= kCap) break;
                size_t n = std::min(buf.size(), static_cast<size_t>(re - a));
                if (n < kNeed) break;
                if (!read_mem(pid, a, buf.data(), n)) continue;
                scanned += n;

                for (size_t i = 0; i + kNeed <= n; i += 8) {
                    uint8_t l = buf[i + g_off.uma_is_local_player];
                    uint8_t t = buf[i + g_off.uma_is_teammate];
                    if (l > 1 || t > 1) continue;

                    uintptr_t anim = 0, root = 0, skel = 0;
                    memcpy(&anim, buf.data() + i + 0xe0, 8);
                    memcpy(&root, buf.data() + i + 0x120, 8);
                    memcpy(&skel, buf.data() + i + 0x138, 8);
                    if (!plausible_ptr(anim) || !plausible_ptr(root) || !plausible_ptr(skel)) continue;

                    uintptr_t addr = a + i;
                    if (uma_idx.find(addr) == uma_idx.end()) {
                        uma_idx[addr] = umas.size();
                        umas.push_back({addr, l, t});
                        if (umas.size() >= 512) break;
                    }
                }
                if (umas.size() >= 512) break;
            }
            if (umas.size() >= 512) break;
        }
        fclose(f);
    }

    std::vector<FoundPlayer> found;
    if (!umas.empty()) {
        uintptr_t min_uma = UINTPTR_MAX, max_uma = 0;
        for (auto& u : umas) {
            if (u.uma < min_uma) min_uma = u.uma;
            if (u.uma > max_uma) max_uma = u.uma;
        }

        // Passo 2: achar quem aponta para esses UMAData (Player + 0xb8)
        char p[64];
        snprintf(p, sizeof(p), "/proc/%d/maps", pid);
        FILE* f = fopen(p, "r");
        if (f) {
            constexpr size_t kChunk = 64 * 1024;
            std::vector<uint8_t> buf(kChunk);
            uint64_t scanned = 0;
            constexpr uint64_t kCap = 1200ULL * 1024 * 1024;
            std::set<uintptr_t> seen_players;
            char line[512];
            while (fgets(line, sizeof(line), f)) {
                uintptr_t rs = 0, re = 0;
                char perms[8] = {}, name[256] = {};
                if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
                if (perms[0] != 'r' || perms[1] != 'w') continue;
                if (skip_region_name(name)) continue;
                if (re - rs < 16) continue;

                for (uintptr_t a = rs; a + 16 <= re; a += kChunk) {
                    if (scanned >= kCap) break;
                    size_t n = std::min(kChunk, static_cast<size_t>(re - a));
                    if (n < 8) break;
                    if (!read_mem(pid, a, buf.data(), n)) continue;
                    scanned += n;

                    for (size_t i = 0; i + 8 <= n; i += 8) {
                        uint64_t v = 0;
                        memcpy(&v, buf.data() + i, 8);
                        if (v < min_uma || v > max_uma) continue;

                        auto it = uma_idx.find(static_cast<uintptr_t>(v));
                        if (it == uma_idx.end()) continue;

                        uintptr_t field_addr = a + i;
                        if (field_addr < g_off.player_umadata) continue;
                        uintptr_t player = field_addr - g_off.player_umadata;
                        if (!plausible_ptr(player)) continue;
                        if (seen_players.count(player)) continue;

                        uintptr_t check_uma = 0;
                        if (!read_mem(pid, player + g_off.player_umadata, &check_uma, 8)) continue;
                        if (check_uma != v) continue;

                        uintptr_t nick = 0;
                        if (!read_mem(pid, player + g_off.player_original_nick_name, &nick, 8)) continue;
                        if (!plausible_ptr(nick)) continue;

                        std::string name_s;
                        if (!read_string(nick, name_s)) continue;

                        uintptr_t av = 0;
                        if (!read_mem(pid, player + g_off.player_avatar_manager, &av, 8)) continue;
                        if (!plausible_ptr(av)) continue;

                        FoundPlayer fp;
                        fp.addr = player;
                        fp.uma = v;
                        fp.nick_ptr = nick;
                        fp.nick = name_s;
                        fp.is_local = (umas[it->second].is_local == 1);
                        fp.is_team = (umas[it->second].is_team == 1);
                        fp.has_pos = get_player_pos(player, fp.pos);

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

    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        g_players = std::move(found);
    }
    g_local_player = local;
}

void start_scan_async() {
    bool expected = false;
    if (!g_scanning.compare_exchange_strong(expected, true)) return;
    std::thread([] {
        scan_anchor();
        g_scanning = false;
    }).detach();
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
    start_scan_async();
    return "OK pid=" + std::to_string(pid) + " scan=started";
}

std::string aim_on() {
    uintptr_t lp = g_local_player.load();
    if (!lp) return "ERR sem_local";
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

std::string esp_cmd() {
    std::lock_guard<std::mutex> lk(g_players_mu);
    int enemies = 0;
    for (auto& p : g_players) {
        if (p.addr == g_local_player.load() || p.is_team || !p.has_pos) continue;
        enemies++;
    }
    return "OK ESP enemies=" + std::to_string(enemies) + " total=" + std::to_string(g_players.size());
}

std::string status_cmd() {
    std::lock_guard<std::mutex> lk(g_players_mu);
    size_t cnt = g_players.size();
    uintptr_t lp = g_local_player.load();
    std::ostringstream o;
    o << "OK players=" << cnt << " local=" << (lp ? "found" : "none");
    for (auto& p : g_players) {
        if (p.addr == lp) {
            std::string n = p.nick;
            if (n.size() > 14) n = n.substr(0, 14);
            o << " nick=\"" << n << "\" pos=" << (p.has_pos ? "ok" : "no");
            break;
        }
    }
    return o.str();
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "RESCAN") { start_scan_async(); return "OK scan=started"; }
    if (cmd == "AIMON") return aim_on();
    if (cmd == "AIMOFF") return aim_off();
    if (cmd == "ESP") return esp_cmd();
    if (cmd == "STATUS") return status_cmd();
    if (cmd == "SETPART") {
        int v = 0; in >> v;
        g_aim_part = v ? 1 : 0;
        return "OK part";
    }
    if (cmd == "SETFOV") {
        float v = 120.0f; in >> v;
        g_fov = v;
        return "OK fov";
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
                        float d = sqrtf(dx * dx + dz * dz);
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
                    start_scan_async();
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
            g_aim_on = false;
            std::lock_guard<std::mutex> lk(g_players_mu);
            g_players.clear();
            sleep(1);
            continue;
        }
        sleep(3);
    }
}

} // namespace

int main() {
    std::thread(aim_loop).detach();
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
