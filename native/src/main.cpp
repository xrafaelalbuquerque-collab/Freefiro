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
constexpr const char* kPackage = "com.dts.freefireth"; // MAX: com.dts.freefiremax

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
std::mutex g_players_mu;
std::vector<FoundPlayer> g_players;
std::atomic<bool> g_scan_truncated{false};
std::map<std::string, bool> g_features;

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

// Decodifica instruções ARM64 simples (LDR/STR unsigned immediate) e procura RET.
std::string resolve_rva(const char* name, uint64_t rva) {
    if (g_pid < 0 || g_base == 0) return "ERR sem_attach";
    uintptr_t addr = g_base.load() + rva;
    uint32_t ins[8] = {};
    if (!read_mem(g_pid.load(), addr, ins, sizeof(ins))) {
        std::ostringstream o;
        o << name << " rva=" << hexv(rva) << " ERR leitura";
        return o.str();
    }
    std::ostringstream o;
    o << name << " rva=" << hexv(rva) << " addr=" << hexv(addr) << " :";
    for (int i = 0; i < 8; ++i) {
        char w[16];
        snprintf(w, sizeof(w), " %08x", ins[i]);
        o << w;
        uint32_t in = ins[i];
        uint32_t op22 = in & 0xFFC00000;
        uint32_t imm12 = (in >> 10) & 0xFFF;
        uint32_t rt = in & 0x1F;
        uint32_t rn = (in >> 5) & 0x1F;
        int64_t off = 0;
        const char* kind = nullptr;
        if (op22 == 0xB9400000) { kind = "LDR_W"; off = imm12 * 4; }
        else if (op22 == 0xF9400000) { kind = "LDR_X"; off = imm12 * 8; }
        else if (op22 == 0xBD400000) { kind = "LDR_S"; off = imm12 * 4; }
        else if (op22 == 0xFD400000) { kind = "LDR_D"; off = imm12 * 8; }
        else if (op22 == 0xB9000000) { kind = "STR_W"; off = imm12 * 4; }
        else if (op22 == 0xF9000000) { kind = "STR_X"; off = imm12 * 8; }
        else if (op22 == 0xBD000000) { kind = "STR_S"; off = imm12 * 4; }
        else if (op22 == 0xFD000000) { kind = "STR_D"; off = imm12 * 8; }
        else if (op22 == 0x39400000) { kind = "LDRB"; off = imm12; }
        else if (op22 == 0x79400000) { kind = "LDRH"; off = imm12 * 2; }
        else if (op22 == 0x39000000) { kind = "STRB"; off = imm12; }
        else if (op22 == 0x79000000) { kind = "STRH"; off = imm12 * 2; }
        if (kind) {
            o << " <" << kind << " [" << rn << ",#" << hexv((uintptr_t)off)
              << "] Rt=" << rt << ">";
        }
        if (in == 0xD65F03C0) {
            o << " <RET>";
            break;
        }
    }
    return o.str();
}

std::string resolve_all() {
    std::ostringstream o;
    o << resolve_rva("get_CurHP", MethodRva::Player_get_CurHP) << "\n";
    o << resolve_rva("get_MaxHP", MethodRva::Player_get_MaxHP) << "\n";
    o << resolve_rva("get_TeamIndex", MethodRva::Player_get_TeamIndex) << "\n";
    o << resolve_rva("get_NickName", MethodRva::Player_get_NickName) << "\n";
    o << resolve_rva("RootTF", MethodRva::Player_RootTF) << "\n";
    o << resolve_rva("get_RootTransform", MethodRva::Player_get_RootTransform) << "\n";
    o << resolve_rva("TF_get_position", MethodRva::Transform_get_position) << "\n";
    o << resolve_rva("TF_get_localPosition", MethodRva::Transform_get_localPosition) << "\n";
    o << resolve_rva("Cam_get_main", MethodRva::Camera_get_main) << "\n";
    o << resolve_rva("Cam_get_worldToCam", MethodRva::Camera_get_worldToCameraMatrix);
    return o.str();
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
    size_t cnt;
    {
        std::lock_guard<std::mutex> lk(g_players_mu);
        cnt = g_players.size();
    }
    std::ostringstream o;
    o << "OK pid=" << pid << " base=" << hexv(base) << " size=" << std::to_string(size)
      << " players=" << cnt;
    if (g_scan_truncated) o << " scan=parcial";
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
    o << "STATUS pid=" << pid << " base=" << hexv(g_base) << " size=" << hexv(g_size)
      << " players=" << cnt
      << " cur_hp=" << (g_off.player_cur_hp == UNKNOWN ? "UNKNOWN" : hexv(g_off.player_cur_hp))
      << " pos=" << (g_off.transform_pos_field == UNKNOWN ? "UNKNOWN" : hexv(g_off.transform_pos_field));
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
    for (size_t i = 0; i < copy.size() && i < 20; ++i) {
        const auto& p = copy[i];
        o << " [" << i << "]=" << hexv(p.addr) << " team=" << p.team
          << " nome=\"" << p.nick << "\" camtf=" << hexv(p.cam_tf);
    }
    return o.str();
}

std::string dumpp(uintptr_t addr, int off, int len) {
    if (len <= 0 || len > 512) return "ERR tamanho";
    if (addr < 0x10000) return "ERR endereco";
    std::vector<uint8_t> b(len);
    if (!read_mem(g_pid.load(), addr + off, b.data(), len)) return "ERR leitura";
    std::ostringstream o;
    o << "DUMP " << hexv(addr) << "+" << hexv(off) << ":";
    for (auto c : b) {
        char t[4];
        snprintf(t, sizeof(t), "%02x", c);
        o << ' ' << t;
    }
    return o.str();
}

bool locked(const std::string& id) {
    static const std::set<std::string> config = {
        "stream_mode", "save_config", "frame_rate", "match_counter", "keybind"
    };
    if (config.count(id)) return false;
    return g_off.player_cur_hp == UNKNOWN || g_off.transform_pos_field == UNKNOWN;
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
    if (cmd == "RESOLVE") {
        std::string what;
        in >> what;
        if (what.empty() || what == "ALL") return resolve_all();
        if (what == "curhp") return resolve_rva("get_CurHP", MethodRva::Player_get_CurHP);
        if (what == "maxhp") return resolve_rva("get_MaxHP", MethodRva::Player_get_MaxHP);
        if (what == "pos") return resolve_rva("TF_get_position", MethodRva::Transform_get_position);
        if (what == "localpos") return resolve_rva("TF_get_localPosition", MethodRva::Transform_get_localPosition);
        if (what == "cam") return resolve_rva("Cam_get_main", MethodRva::Camera_get_main);
        return "ERR uso: RESOLVE ALL|curhp|maxhp|pos|localpos|cam";
    }
    if (cmd == "DUMP") {
        std::string a;
        int off = 0, len = 0;
        in >> a >> off >> len;
        if (a.empty()) return "ERR uso: DUMP <addr> <off> <len>";
        uintptr_t addr = strtoull(a.c_str(), nullptr, 0);
        return dumpp(addr, off, len);
    }
    if (cmd == "SET") {
        std::string id;
        int v = 0;
        in >> id >> v;
        if (locked(id)) return "LOCKED " + id;
        g_features[id] = v != 0;
        return "OK " + id;
    }
    if (cmd == "SETF") {
        std::string id;
        float v = 0;
        in >> id >> v;
        if (locked(id)) return "LOCKED " + id;
        return "OK " + id;
    }
    if (cmd == "SKIN") return "LOCKED skin_changer";
    return "ERR comando_desconhecido";
}

void serve_client(int fd) {
    FILE* in = fdopen(fd, "r");
    if (!in) {
        close(fd);
        return;
    }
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
