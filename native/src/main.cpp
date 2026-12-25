#include <arpa/inet.h>
#include <dirent.h>
#include <elf.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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
    uintptr_t klass = 0;
    uintptr_t uma = 0;
    std::string nick;
    bool is_local = false;
    bool is_team = false;
    bool has_pos = false;
    float pos[3] = {0, 0, 0};
    float height = 1.75f;
    float radius = 0.35f;
};

std::atomic<int> g_pid{-1};
std::atomic<uintptr_t> g_base{0};
std::atomic<size_t> g_size{0};
std::atomic<uintptr_t> g_local_player{0};
std::atomic<bool> g_aim_on{false};
std::atomic<int> g_aim_part{1};
std::atomic<float> g_aim_fov{165.0f};
std::atomic<bool> g_esp_on{false};
std::atomic<bool> g_scanning{false};
std::atomic<long long> g_attach_ms{0};
std::atomic<long long> g_last_scan_ms{0};

std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;

std::atomic<int> g_pos_mode{0};
std::atomic<uint64_t> g_pos_off{0};

std::mutex g_clients_mu;
std::set<int> g_clients;

float g_backup_quat[4] = {};
std::atomic<bool> g_has_backup{false};

long long now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

std::string hexv(uintptr_t v) {
    char b[32];
    snprintf(b, sizeof(b), "0x%lx", (unsigned long)v);
    return b;
}

std::string hex_encode(const std::string& in) {
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        out += hex[c >> 4];
        out += hex[c & 15];
    }
    return out;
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
    int units = 0;
    for (char16_t c : w) {
        if (c == 0) break;
        if (c < 0x20) return false;
        units++;
        if (c >= 0x20 && c <= 0x7e) out += static_cast<char>(c);
        else out += '?';
    }
    return units >= 2;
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
    static const char* bad[] = {".so", ".dex", ".art", ".oat", ".vdex", ".jar", ".apk",
                                "/data/app", "/system", "/vendor",
                                "[stack]", "[vdso]", "[vvar]", "[vsyscall]"};
    for (auto b : bad) if (strstr(name, b)) return true;
    return false;
}

bool valid_vec3(const float v[3]) {
    if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) return false;
    float m = std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]);
    return m > 0.001f && m < 100000.0f;
}

bool read_vec3_at(uintptr_t addr, float out[3]) {
    float v[3];
    if (!read_mem(g_pid.load(), addr, v, 12)) return false;
    if (!valid_vec3(v)) return false;
    out[0] = v[0]; out[1] = v[1]; out[2] = v[2];
    return true;
}

bool read_native_transform(uintptr_t tf, float pos[3], float quat[4]) {
    if (!plausible_ptr(tf)) return false;
    uintptr_t native = 0;
    if (!rd(tf + g_off.transform_cached_ptr, native) || !plausible_ptr(native)) return false;
    float p[3];
    if (!read_mem(g_pid.load(), native + g_off.transform_position, p, 12)) return false;
    if (!valid_vec3(p)) return false;
    pos[0] = p[0]; pos[1] = p[1]; pos[2] = p[2];

    if (quat) {
        float q[4] = {0, 0, 0, 1};
        if (read_mem(g_pid.load(), native + g_off.transform_rotation, q, 16)) {
            float n = q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3];
            if (std::isfinite(n) && n > 0.5f && n < 1.5f) {
                quat[0] = q[0]; quat[1] = q[1]; quat[2] = q[2]; quat[3] = q[3];
            }
        }
    }
    return true;
}

bool read_camera_pose(uintptr_t lp, float pos[3], float quat[4]) {
    uintptr_t cam_tf = 0;
    if (!rd(lp + g_off.player_main_camera_transform, cam_tf)) return false;
    if (!read_native_transform(cam_tf, pos, quat)) return false;
    float mag = std::fabs(pos[0]) + std::fabs(pos[1]) + std::fabs(pos[2]);
    return mag > 20.0f && mag < 50000.0f;
}

bool valid_uma(int pid, uintptr_t addr, uint8_t& is_local, uint8_t& is_team) {
    if (!plausible_ptr(addr)) return false;
    uint8_t flags[2] = {};
    if (!read_mem(pid, addr + g_off.uma_is_local_player, flags, 2)) return false;
    if (flags[0] > 1 || flags[1] > 1) return false;
    uintptr_t root = 0, anim = 0;
    read_mem(pid, addr + g_off.uma_root, &root, 8);
    read_mem(pid, addr + g_off.uma_animator, &anim, 8);
    if (!plausible_ptr(root) && !plausible_ptr(anim)) return false;
    is_local = flags[0];
    is_team = flags[1];
    return true;
}

bool validate_player(int pid, uintptr_t addr, FoundPlayer& out) {
    uintptr_t klass = 0;
    if (!read_mem(pid, addr, &klass, 8) || !plausible_ptr(klass)) return false;

    uintptr_t uma = 0;
    if (!read_mem(pid, addr + g_off.player_umadata, &uma, 8)) return false;
    uint8_t is_l = 0, is_t = 0;
    if (!valid_uma(pid, uma, is_l, is_t)) return false;

    uintptr_t nick_ptr = 0;
    if (!read_mem(pid, addr + g_off.player_original_nick_name, &nick_ptr, 8) || !plausible_ptr(nick_ptr)) return false;
    std::string nick;
    if (!read_nick_string(nick_ptr, nick)) return false;

    uintptr_t av = 0;
    if (!read_mem(pid, addr + g_off.player_avatar_manager, &av, 8) || !plausible_ptr(av)) return false;

    uint32_t team_mode = 0;
    if (read_mem(pid, addr + g_off.player_team_mode_id, &team_mode, 4) && team_mode > 200) return false;

    float h = 1.75f, r = 0.35f;
    float hh = 0, rr = 0;
    if (read_mem(pid, uma + g_off.uma_height, &hh, 4) && std::isfinite(hh) && hh > 0.5f && hh < 3.0f) h = hh;
    if (read_mem(pid, uma + g_off.uma_radius, &rr, 4) && std::isfinite(rr) && rr > 0.05f && rr < 1.5f) r = rr;

    out.addr = addr;
    out.klass = klass;
    out.uma = uma;
    out.nick = nick;
    out.is_local = (is_l == 1);
    out.is_team = (is_t == 1);
    out.height = h;
    out.radius = r;
    out.has_pos = false;
    return true;
}

void calibrate_pos(uintptr_t lp) {
    float cam[3], camq[4];
    if (!read_camera_pose(lp, cam, camq)) return;

    const uint64_t tf_cands[] = {0x58, 0x780, 0xb88, 0x1a08};
    for (uint64_t off : tf_cands) {
        uintptr_t tf = 0;
        if (!rd(lp + off, tf)) continue;
        float p[3];
        if (!read_native_transform(tf, p, nullptr)) continue;
        float dx = p[0] - cam[0], dy = p[1] - cam[1], dz = p[2] - cam[2];
        float d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (d > 0.8f && d < 15.0f) {
            g_pos_off = off;
            g_pos_mode = 1;
            return;
        }
    }

    const uint64_t vec_cands[] = {0x110, 0x28c, 0x398, 0x3bc, 0x944, 0x950, 0x1a24};
    for (uint64_t off : vec_cands) {
        float p[3];
        if (!read_vec3_at(lp + off, p)) continue;
        float dx = p[0] - cam[0], dy = p[1] - cam[1], dz = p[2] - cam[2];
        float d = sqrtf(dx*dx + dy*dy + dz*dz);
        if (d > 0.8f && d < 15.0f) {
            g_pos_off = off;
            g_pos_mode = 2;
            return;
        }
    }
}

bool get_player_pos(uintptr_t player, float out[3]) {
    int mode = g_pos_mode.load();
    uint64_t off = g_pos_off.load();
    if (mode == 1) {
        uintptr_t tf = 0;
        if (!rd(player + off, tf)) return false;
        return read_native_transform(tf, out, nullptr);
    }
    if (mode == 2) {
        return read_vec3_at(player + off, out);
    }
    return false;
}

bool valid_quat_raw(const float q[4]) {
    for (int i = 0; i < 4; ++i) if (!std::isfinite(q[i])) return false;
    float n = q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3];
    return n > 0.7f && n < 1.3f;
}

struct Snap {
    bool valid = false;
    uintptr_t cam_native = 0;
    uintptr_t lp_native = 0;
    std::map<uint64_t, std::array<float, 3>> cam_vecs;
    std::map<uint64_t, std::array<float, 3>> lp_vecs;
    std::map<uint64_t, std::array<float, 3>> player_vecs;
    std::map<uint64_t, std::array<float, 4>> cam_quats;
    std::map<uint64_t, std::array<float, 4>> lp_quats;
};

Snap g_snap;
std::mutex g_snap_mu;

Snap take_snap() {
    Snap s;
    int pid = g_pid.load();
    uintptr_t lp = g_local_player.load();
    if (pid < 0 || !lp) return s;

    uintptr_t cam_tf = 0;
    if (!rd(lp + g_off.player_main_camera_transform, cam_tf) || !plausible_ptr(cam_tf)) return s;
    uintptr_t cam_native = 0;
    if (!rd(cam_tf + g_off.transform_cached_ptr, cam_native) || !plausible_ptr(cam_native)) return s;
    s.cam_native = cam_native;

    uintptr_t lp_native = 0;
    const uint64_t tf_cands[] = {0x58, 0x780, 0xb88, 0x1a08};
    for (uint64_t off : tf_cands) {
        uintptr_t tf = 0;
        if (!rd(lp + off, tf) || !plausible_ptr(tf)) continue;
        uintptr_t nat = 0;
        if (rd(tf + g_off.transform_cached_ptr, nat) && plausible_ptr(nat)) {
            lp_native = nat;
            break;
        }
    }
    s.lp_native = lp_native;

    for (uint64_t off = 0x28; off <= 0x88; off += 4) {
        float v[3];
        if (read_mem(pid, cam_native + off, v, 12) && valid_vec3(v))
            s.cam_vecs[off] = {v[0], v[1], v[2]};
        if (lp_native && read_mem(pid, lp_native + off, v, 12) && valid_vec3(v))
            s.lp_vecs[off] = {v[0], v[1], v[2]};
    }
    for (uint64_t off = 0x28; off <= 0x78; off += 4) {
        float q[4];
        if (read_mem(pid, cam_native + off, q, 16) && valid_quat_raw(q))
            s.cam_quats[off] = {q[0], q[1], q[2], q[3]};
        if (lp_native && read_mem(pid, lp_native + off, q, 16) && valid_quat_raw(q))
            s.lp_quats[off] = {q[0], q[1], q[2], q[3]};
    }
    const uint64_t pv_cands[] = {0x110, 0x28c, 0x398, 0x3bc, 0x944, 0x950, 0x1a24};
    for (uint64_t off : pv_cands) {
        float v[3];
        if (read_mem(pid, lp + off, v, 12) && valid_vec3(v))
            s.player_vecs[off] = {v[0], v[1], v[2]};
    }
    s.valid = true;
    return s;
}

float vec3_dist(const std::array<float,3>& a, const std::array<float,3>& b) {
    float dx = a[0]-b[0], dy = a[1]-b[1], dz = a[2]-b[2];
    return sqrtf(dx*dx + dy*dy + dz*dz);
}

float quat_angle_deg(const std::array<float,4>& a, const std::array<float,4>& b) {
    float dot = a[0]*b[0] + a[1]*b[1] + a[2]*b[2] + a[3]*b[3];
    dot = std::fabs(dot);
    if (dot > 1.0f) dot = 1.0f;
    return 2.0f * acosf(dot) * 180.0f / 3.14159265f;
}

std::string diag_compare(const Snap& prev, const Snap& cur) {
    std::ostringstream o;
    int printed = 0;
    auto emit = [&](const char* buf) {
        if (printed < 16) { o << buf << "\n"; printed++; }
    };

    auto rot = [&](const char* tag, const std::map<uint64_t, std::array<float,4>>& pm,
                   const std::map<uint64_t, std::array<float,4>>& cm, uint64_t key) {
        auto a = pm.find(key); auto b = cm.find(key);
        if (a == pm.end() || b == cm.end()) return;
        float ang = quat_angle_deg(a->second, b->second);
        if (ang > 2.0f && ang < 150.0f) {
            char buf[160];
            snprintf(buf, sizeof(buf), "D: ROT %s@0x%lx ang=%.1f q=%.3f,%.3f,%.3f,%.3f",
                     tag, (unsigned long)key, ang, b->second[0], b->second[1], b->second[2], b->second[3]);
            emit(buf);
        }
    };

    auto mov = [&](const char* tag, const std::map<uint64_t, std::array<float,3>>& pm,
                   const std::map<uint64_t, std::array<float,3>>& cm, uint64_t key) {
        auto a = pm.find(key); auto b = cm.find(key);
        if (a == pm.end() || b == cm.end()) return;
        float d = vec3_dist(a->second, b->second);
        if (d > 0.05f && d < 300.0f) {
            char buf[160];
            snprintf(buf, sizeof(buf), "D: MOVE %s@0x%lx d=%.2f v=%.2f,%.2f,%.2f",
                     tag, (unsigned long)key, d, b->second[0], b->second[1], b->second[2]);
            emit(buf);
        }
    };

    rot("cam_q", prev.cam_quats, cur.cam_quats, 0x38);
    rot("lp_q", prev.lp_quats, cur.lp_quats, 0x38);
    mov("cam_v", prev.cam_vecs, cur.cam_vecs, 0x48);
    mov("lp_v", prev.lp_vecs, cur.lp_vecs, 0x48);

    const uint64_t pv_cands[] = {0x110, 0x28c, 0x398, 0x3bc, 0x944, 0x950, 0x1a24};
    for (uint64_t k : pv_cands) mov("p_v", prev.player_vecs, cur.player_vecs, k);

    for (auto& kv : cur.cam_quats) if (kv.first != 0x38) rot("cam_q", prev.cam_quats, cur.cam_quats, kv.first);
    for (auto& kv : cur.lp_quats) if (kv.first != 0x38) rot("lp_q", prev.lp_quats, cur.lp_quats, kv.first);
    for (auto& kv : cur.cam_vecs) if (kv.first != 0x48) mov("cam_v", prev.cam_vecs, cur.cam_vecs, kv.first);
    for (auto& kv : cur.lp_vecs) if (kv.first != 0x48) mov("lp_v", prev.lp_vecs, cur.lp_vecs, kv.first);

    return o.str();
}

std::string diag_pos() {
    Snap cur = take_snap();
    if (!cur.valid) return "D: BEGIN\nD: SNAP_FAIL (sem local/camera)\nD: END";
    std::lock_guard<std::mutex> lk(g_snap_mu);
    if (!g_snap.valid) {
        g_snap = cur;
        g_snap.valid = true;
        return "D: BEGIN\nD: SNAP1 OK. Ande reto sem girar e toque DIAG POS de novo; depois gire a camera e toque de novo.\nD: END";
    }
    std::string res = diag_compare(g_snap, cur);
    g_snap = cur;
    if (res.empty()) res = "D: sem mudanca relevante (andou/girou?)\n";
    return "D: BEGIN\n" + res + "D: END";
}

void scan_players() {
    int pid = g_pid.load();
    if (pid < 0) return;

    std::vector<FoundPlayer> candidates;
    std::map<uintptr_t, int> klass_count;

    char p[64];
    snprintf(p, sizeof(p), "/proc/%d/maps", pid);
    FILE* f = fopen(p, "r");
    if (!f) return;

    constexpr size_t kChunk = 1024 * 1024;
    constexpr size_t kNeed = 0x800;
    std::vector<uint8_t> buf(kChunk + kNeed);
    uint64_t scanned = 0;
    uint64_t next_pause = 64ULL * 1024 * 1024;
    constexpr uint64_t kCap = 2048ULL * 1024 * 1024;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        uintptr_t rs = 0, re = 0;
        char perms[8] = {}, name[256] = {};
        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
        if (perms[0] != 'r' || perms[1] != 'w') continue;
        if (skip_region(name)) continue;
        if (re - rs < 1024 * 1024) continue;

        for (uintptr_t a = rs; a + kNeed <= re; a += kChunk) {
            if (scanned >= kCap) break;
            size_t n = std::min(buf.size(), static_cast<size_t>(re - a));
            if (n < kNeed) break;
            if (!read_mem(pid, a, buf.data(), n)) continue;
            scanned += n;

            if (scanned >= next_pause) {
                usleep(2000);
                next_pause += 64ULL * 1024 * 1024;
            }

            size_t limit = n - kNeed;
            for (size_t i = 0; i <= limit; i += 8) {
                uintptr_t uma = 0, nick = 0, av = 0;
                memcpy(&uma, buf.data() + i + g_off.player_umadata, 8);
                if (!plausible_ptr(uma)) continue;
                memcpy(&nick, buf.data() + i + g_off.player_original_nick_name, 8);
                if (!plausible_ptr(nick)) continue;
                memcpy(&av, buf.data() + i + g_off.player_avatar_manager, 8);
                if (!plausible_ptr(av)) continue;

                FoundPlayer fp;
                if (!validate_player(pid, a + i, fp)) continue;
                klass_count[fp.klass]++;
                candidates.push_back(std::move(fp));
                if (candidates.size() >= 256) break;
            }
            if (candidates.size() >= 256) break;
        }
        if (candidates.size() >= 256) break;
    }
    fclose(f);

    std::vector<FoundPlayer> found;
    uintptr_t dominant = 0;
    int best_count = 0;
    for (auto& kv : klass_count) {
        if (kv.second > best_count) { best_count = kv.second; dominant = kv.first; }
    }
    if (dominant != 0) {
        for (auto& fp : candidates) {
            if (fp.klass == dominant) found.push_back(std::move(fp));
        }
    }

    uintptr_t local = 0;
    for (auto& fp : found) if (fp.is_local) { local = fp.addr; break; }

    if (local) {
        g_pos_mode = 0;
        g_pos_off = 0;
        calibrate_pos(local);
        for (auto& fp : found) fp.has_pos = get_player_pos(fp.addr, fp.pos);
    }

    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        g_players = std::move(found);
    }
    g_local_player = local;
}

void trigger_scan(bool force = false) {
    if (g_pid.load() < 0) return;
    long long now = now_ms();
    if (!force && now - g_last_scan_ms.load() < 15000) return;
    bool expected = false;
    if (!g_scanning.compare_exchange_strong(expected, true)) return;
    g_last_scan_ms = now;
    std::thread([] {
        scan_players();
        g_scanning = false;
    }).detach();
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
    g_attach_ms = now_ms();
    g_last_scan_ms = 0;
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

void quat_axes(const float q[4], float right[3], float up[3], float forward[3]) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    right[0] = 1 - 2*(y*y + z*z);
    right[1] = 2*(x*y + w*z);
    right[2] = 2*(x*z - w*y);
    up[0] = 2*(x*y - w*z);
    up[1] = 1 - 2*(x*x + z*z);
    up[2] = 2*(y*z + w*x);
    forward[0] = 2*(x*z + w*y);
    forward[1] = 2*(y*z - w*x);
    forward[2] = 1 - 2*(x*x + y*y);
}

void aim_loop() {
    for (;;) {
        if (g_aim_on && g_pid > 0) {
            uintptr_t lp = g_local_player.load();
            float cam[3], camq[4];
            if (lp && read_camera_pose(lp, cam, camq)) {
                float right[3], up[3], forward[3];
                quat_axes(camq, right, up, forward);
                float fov_half = g_aim_fov.load() * 0.5f * 3.14159265f / 180.0f;
                float cos_fov = cosf(fov_half);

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
                    float h_off = p.height * (part ? 0.90f : 0.65f);
                    float dx = p.pos[0] - cam[0];
                    float dy = (p.pos[1] + h_off) - cam[1];
                    float dz = p.pos[2] - cam[2];
                    float horiz = sqrtf(dx*dx + dz*dz);
                    float dist = sqrtf(dx*dx + dy*dy + dz*dz);
                    if (dist < 0.5f || dist > 300.f) continue;
                    float inv = 1.0f / dist;
                    float dot = (dx*forward[0] + dy*forward[1] + dz*forward[2]) * inv;
                    if (dot < cos_fov) continue;
                    if (dist < best_d) {
                        best_yaw = atan2f(dx, dz);
                        best_pitch = -atan2f(dy, horiz);
                        best_d = dist;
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
        usleep(20000);
    }
}

void broadcast_line(const std::string& line) {
    std::lock_guard<std::mutex> lk(g_clients_mu);
    for (int fd : g_clients) {
        send(fd, line.data(), line.size(), MSG_NOSIGNAL);
    }
}

void esp_loop() {
    for (;;) {
        if (!g_esp_on || g_pid < 0) {
            usleep(50000);
            continue;
        }
        uintptr_t lp = g_local_player.load();
        float cam[3], camq[4];
        if (!lp || !read_camera_pose(lp, cam, camq)) {
            broadcast_line("ESP|0|\n");
            usleep(80 * 1000);
            continue;
        }
        float right[3], up[3], forward[3];
        quat_axes(camq, right, up, forward);

        std::vector<FoundPlayer> copy;
        {
            std::lock_guard<std::mutex> lk(g_players_mu);
            copy = g_players;
        }

        std::ostringstream entries;
        int count = 0;
        for (auto& p : copy) {
            if (p.addr == lp || p.is_team || !p.has_pos) continue;
            float dx = p.pos[0] - cam[0];
            float dy = p.pos[1] - cam[1];
            float dz = p.pos[2] - cam[2];
            float dist = sqrtf(dx*dx + dy*dy + dz*dz);
            if (dist < 0.5f || dist > 250.f) continue;
            float cx = dx*right[0] + dy*right[1] + dz*right[2];
            float cy = dx*up[0] + dy*up[1] + dz*up[2];
            float cz = dx*forward[0] + dy*forward[1] + dz*forward[2];
            if (cz <= 0.2f) continue;

            std::string hex_name = hex_encode(p.nick);
            char buf[256];
            snprintf(buf, sizeof(buf), "%.3f,%.3f,%.3f,%.1f,%.2f,%.2f,%s",
                     cx, cy, cz, dist, p.radius * 2.0f, p.height, hex_name.c_str());
            if (count > 0) entries << ";";
            entries << buf;
            count++;
            if (count >= 30) break;
        }
        std::ostringstream line;
        line << "ESP|" << count << "|" << entries.str() << "\n";
        broadcast_line(line.str());
        usleep(40 * 1000);
    }
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "AIMON") return aim_on();
    if (cmd == "AIMOFF") return aim_off();
    if (cmd == "DIAGPOS") return diag_pos();
    if (cmd == "ESPON") {
        int v = 0; in >> v;
        g_esp_on = (v != 0);
        if (!g_esp_on) broadcast_line("ESP|0|\n");
        return std::string("OK ESP ") + (g_esp_on ? "ON" : "OFF");
    }
    if (cmd == "SETPART") {
        int v = 0; in >> v;
        g_aim_part = v ? 1 : 0;
        return "OK part";
    }
    if (cmd == "SETFOV") {
        float v = 165.0f; in >> v;
        if (v >= 10.0f && v <= 360.0f) g_aim_fov = v;
        return "OK fov";
    }
    if (cmd == "STATUS") return status_str();
    return "ERR comando_desconhecido";
}

void serve_client(int fd) {
    {
        std::lock_guard<std::mutex> lk(g_clients_mu);
        g_clients.insert(fd);
    }
    FILE* in = fdopen(fd, "r");
    if (!in) {
        std::lock_guard<std::mutex> lk(g_clients_mu);
        g_clients.erase(fd);
        close(fd);
        return;
    }
    char buf[512];
    while (fgets(buf, sizeof(buf), in)) {
        std::string l(buf);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
        std::string out = handle(l) + "\n";
        send(fd, out.data(), out.size(), MSG_NOSIGNAL);
    }
    fclose(in);
    {
        std::lock_guard<std::mutex> lk(g_clients_mu);
        g_clients.erase(fd);
    }
}

void auto_thread() {
    int ticks = 0;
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
                    g_attach_ms = now_ms();
                    g_last_scan_ms = 0;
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
            g_esp_on = false;
            {
              std::lock_guard<std::mutex> lk(g_players_mu);
                g_players.clear();
            }
            sleep(1);
            continue;
        }

        long long now = now_ms();
        if (now - g_attach_ms.load() > 8000) {
            size_t cnt;
            uintptr_t lp = g_local_player.load();
            {
                std::lock_guard<std::mutex> lk(g_players_mu);
                cnt = g_players.size();
            }
            if ((cnt == 0 || lp == 0) && !g_scanning) {
                trigger_scan();
            } else if (lp != 0 && ticks % 10 == 0) {
                uintptr_t uma = 0;
                if (!rd(lp + g_off.player_umadata, uma) || !plausible_ptr(uma)) {
                    g_local_player = 0;
                    trigger_scan(true);
                }
            }
        }
        ticks++;
        sleep(1);
    }
}

} // namespace

int main() {
    std::thread(aim_loop).detach();
    std::thread(esp_loop).detach();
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
