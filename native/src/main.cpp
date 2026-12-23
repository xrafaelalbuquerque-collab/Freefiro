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
#include <cstdio>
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
    uint32_t team = 0;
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
std::mutex g_feat_mu;
std::map<std::string, bool> g_features;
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
    return process_vm_writev(pid, &l, 1, &r, 1, 0) == static_cast<ssize_t>(len);
}

template <class T>
bool rd(uintptr_t a, T& v) {
    return read_mem(g_pid.load(), a, &v, sizeof(T));
}

bool plausible_ptr(uintptr_t p) {
    return p > 0x10000 && p < 0x00007fffffffffffULL && (p % 8) == 0;
}

std::string read_string(uintptr_t s) {
    if (!plausible_ptr(s)) return {};
    int32_t len = 0;
    if (!rd(s + g_off.string_length, len) || len <= 0 || len > 64) return {};
    std::u16string w(len, u'\0');
    if (!read_mem(g_pid.load(), s + g_off.string_chars, w.data(), len * 2)) return {};
    std::string out;
    for (char16_t c : w) {
        if (c >= 0x20 && c <= 0x7e) out += static_cast<char>(c);
        else if (c != 0) out += '?';
    }
    return out;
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
    uint32_t ins[24] = {};
    if (!read_mem(g_pid.load(), addr, ins, sizeof(ins))) return d;
    for (int i = 0; i < 24; ++i) {
        uint32_t in = ins[i];
        if (in == 0xD65F03C0) break;
        uint32_t op22 = in & 0xFFC00000;
        uint32_t imm12 = (in >> 10) & 0xFFF;
        uint32_t rn = (in >> 5) & 0x1F;
        if (rn != 0) continue;
        if (op22 == 0xB9400000) { d.off = imm12 * 4; d.kind = 'W'; return d; }
        if (op22 == 0xF9400000) { d.off = imm12 * 8; d.kind = 'X'; return d; }
        if (op22 == 0xBD400000) { d.off = imm12 * 4; d.kind = 'S'; return d; }
        if (op22 == 0xFD400000) { d.off = imm12 * 8; d.kind = 'D'; return d; }
    }
    return d;
}

bool write_hp(int pid, uintptr_t lp, int off, char kind, double vf, int64_t vi) {
    if (pid < 0 || lp < 0x10000 || off < 0) return false;
    uintptr_t addr = lp + off;
    if (kind == 'S') { float f = (float)vf; return write_mem(pid, addr, &f, 4); }
    if (kind == 'D') { double d = vf; return write_mem(pid, addr, &d, 8); }
    if (kind == 'W') { int32_t i = (int32_t)vi; return write_mem(pid, addr, &i, 4); }
    if (kind == 'X') { int64_t x = vi; return write_mem(pid, addr, &x, 8); }
    return false;
}

double read_max_hp(int pid, uintptr_t lp) {
    if (pid < 0 || lp < 0x10000 || g_max_hp_off < 0) return 200.0;
    uintptr_t addr = lp + g_max_hp_off;
    if (g_max_hp_kind == 'S') { float f = 200.0f; if (read_mem(pid, addr, &f, 4) && f > 1 && f < 10000) return f; }
    if (g_max_hp_kind == 'D') { double d = 200.0; if (read_mem(pid, addr, &d, 8) && d > 1 && d < 10000) return d; }
    if (g_max_hp_kind == 'W') { int32_t i = 200; if (read_mem(pid, addr, &i, 4) && i > 1 && i < 10000) return i; }
    if (g_max_hp_kind == 'X') { int64_t x = 200; if (read_mem(pid, addr, &x, 8) && x > 1 && x < 10000) return x; }
    return 200.0;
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
    constexpr size_t kNeed = 0x518;
    std::vector<uint8_t> buf(kChunk);
    uint64_t scanned = 0;
    constexpr uint64_t kScanCap = 512ULL * 1024 * 1024;

    char line[512];
    while (fgets(line, sizeof(line), f)) {
        uintptr_t rs = 0, re = 0;
        char perms[8] = {}, name[256] = {};
        if (sscanf(line, "%lx-%lx %7s %*s %*s %*s %255s", &rs, &re, perms, name) < 3) continue;
        if (perms[0] != 'r' || perms[1] != 'w') continue;
        if (strstr(name, ".so") || strstr(name, ".dex")) continue;
        size_t rlen = re - rs;
        if (rlen < kNeed) continue;
        for (uintptr_t a = rs; a + kNeed <= re; a += kChunk) {
            if (scanned >= kScanCap) {
                g_scan_truncated = true;
                break;
            }
            size_t n = std::min(kChunk, static_cast<size_t>(re - a));
            if (n < kNeed) break;
            if (!read_mem(pid, a, buf.data(), n)) continue;
            scanned += n;
            for (size_t i = 0; i + kNeed <= n; i += 8) {
                uint32_t team = 0;
                memcpy(&team, buf.data() + i + g_off.player_team_mode_id, 4);
                if (team > 64) continue;
                uintptr_t nick = 0, cam = 0;
                memcpy(&nick, buf.data() + i + g_off.player_original_nick_name, 8);
                memcpy(&cam, buf.data() + i + g_off.player_main_camera_transform, 8);
                if (!plausible_ptr(nick)) continue;
                std::string name = read_string(nick);
                if (name.size() < 2) continue;
                uintptr_t addr = a + i;
                if (seen.insert(addr).second) {
                    found.push_back({addr, team, nick, plausible_ptr(cam) ? cam : 0, name});
                    if (found.size() >= 200) break;
                }
            }
            if (found.size() >= 200) break;
        }
        if (found.size() >= 200) break;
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
    if (hp.off >= 0) g_off.player_cur_hp = (uint64_t)hp.off;

    auto mhp = decode_getter(MethodRva::Player_get_MaxHP);
    g_max_hp_off = mhp.off;
    g_max_hp_kind = mhp.kind;

    o << "RESOLVE curHP=";
    if (hp.off >= 0) o << hexv((uintptr_t)hp.off) << " (" << hp.kind << ")";
    else o << "UNKNOWN";
    o << " maxHP=";
    if (mhp.off >= 0) o << hexv((uintptr_t)mhp.off) << " (" << mhp.kind << ")";
    else o << "UNKNOWN";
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
    o << "OK pid=" << pid << " base=" << hexv(base) << " players=" << cnt << " | " << res;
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
    o << "STATUS players=" << cnt << " local=" << hexv(g_local_player.load())
      << " curHP=" << (g_cur_hp_off >= 0 ? hexv((uintptr_t)g_cur_hp_off) : "UNKNOWN");
    return o.str();
}

std::string probe() {
    std::vector<FoundPlayer> copy;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        copy = g_players;
    }
    if (copy.empty()) return "PROBE players=0";
    std::ostringstream o;
    o << "PROBE players=" << copy.size();
    for (size_t i = 0; i < copy.size() && i < 30; ++i) {
        const auto& p = copy[i];
        o << " [" << i << "]=" << hexv(p.addr) << " team=" << p.team
          << " nome=\"" << p.nick << "\"";
    }
    return o.str();
}

std::string handle(const std::string& line) {
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "PING") return "PONG";
    if (cmd == "ATTACH") return attach();
    if (cmd == "RESCAN" || cmd == "FIND") { scan_players(); return probe(); }
    if (cmd == "STATUS") return status();
    if (cmd == "PROBE") return probe();
    if (cmd == "RESOLVE") return auto_resolve();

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
                if (idx >= 0 && idx < (int)g_players.size()) {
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
        double m = read_max_hp(g_pid.load(), lp);
        bool ok = write_hp(g_pid.load(), lp, g_cur_hp_off, g_cur_hp_kind, m, (int64_t)m);
        return ok ? "OK heal" : "ERR falha_escrita";
    }

    if (cmd == "SET") {
        std::string id;
        int v = 0;
        in >> id >> v;
        if (id == "god_mode" || id == "max_hp") {
            uintptr_t lp = g_local_player.load();
            if (!lp || g_cur_hp_off < 0) return "LOCKED " + id;
            std::lock_guard<std::mutex> lk(g_feat_mu);
            g_features[id] = v != 0;
            return "OK " + id;
        }
        static const std::set<std::string> config = {
            "stream_mode", "save_config", "frame_rate", "match_counter", "keybind"
        };
        if (config.count(id)) {
            std::lock_guard<std::mutex> lk(g_feat_mu);
            g_features[id] = v != 0;
            return "OK " + id;
        }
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

void feature_loop() {
    for (;;) {
        int pid = g_pid.load();
        uintptr_t lp = g_local_player.load();
        bool god = false;
        {
            std::lock_guard<std::mutex> lk(g_feat_mu);
            auto it = g_features.find("god_mode");
            if (it != g_features.end()) god = it->second;
        }
        if (pid > 0 && lp && g_cur_hp_off >= 0 && god) {
            double m = read_max_hp(pid, lp);
            write_hp(pid, lp, g_cur_hp_off, g_cur_hp_kind, m, (int64_t)m);
        }
        usleep(150000);
    }
}

} // namespace

int main() {
    std::thread(feature_loop).detach();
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
