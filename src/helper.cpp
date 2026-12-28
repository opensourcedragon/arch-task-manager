// The part that runs as root, once you've given your password. It only reads: how much each process sends and
// receives, what other users' processes read and write, and the processor's power use. It prints the running
// totals once a second and leaves as soon as the task manager does.
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <map>
#include <net/if_arp.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <unordered_map>

using u64 = unsigned long long;
static std::unordered_map<unsigned, int> owners;       // (protocol, port) -> pid
static std::map<int, u64> bytesOf;
static std::unordered_map<unsigned, u64> waiting;      // traffic whose owner isn't known yet

static u64 readNumber(const std::string &path)
{
    u64 v = 0;
    if (FILE *f = fopen(path.c_str(), "re")) { if (fscanf(f, "%llu", &v) != 1) v = 0; fclose(f); }
    return v;
}
template<class F> static void pids(F f)
{
    if (DIR *d = opendir("/proc")) {
        while (auto *e = readdir(d)) if (int p = atoi(e->d_name); p > 0) f(p, "/proc/" + std::string(e->d_name));
        closedir(d);
    }
}
static void findOwners()
{
    std::unordered_map<u64, unsigned> ports;           // socket -> (protocol, port)
    for (auto [file, proto] : {std::pair{"/proc/net/tcp", 6u}, {"/proc/net/tcp6", 6u}, {"/proc/net/udp", 17u}, {"/proc/net/udp6", 17u}}) {
        FILE *f = fopen(file, "re");
        if (!f) continue;
        char line[512];
        while (fgets(line, sizeof line, f)) {
            unsigned port; u64 inode;
            if (sscanf(line, " %*d: %*[0-9A-Fa-f]:%x %*[0-9A-Fa-f]:%*x %*x %*x:%*x %*x:%*x %*x %*u %*u %llu", &port, &inode) == 2 && inode) ports[inode] = proto << 16 | port;
        }
        fclose(f);
    }
    owners.clear();
    pids([&](int pid, const std::string &base) {
        DIR *d = opendir((base + "/fd").c_str());
        if (!d) return;
        char comm[32] = {};
        if (int c = open((base + "/comm").c_str(), O_RDONLY | O_CLOEXEC); c >= 0) { if (read(c, comm, 31) < 0) comm[0] = 0; close(c); }
        const bool wine = !strncmp(comm, "wineserver", 10);   // holds copies of its programs' connections
        while (auto *e = readdir(d)) {
            char buf[64]; const ssize_t n = readlinkat(dirfd(d), e->d_name, buf, sizeof buf - 1);
            if (n < 9 || strncmp(buf, "socket:[", 8)) continue;
            buf[n] = 0;
            if (auto it = ports.find(strtoull(buf + 8, nullptr, 10)); it != ports.end() && !(wine && owners.count(it->second))) owners[it->second] = pid;
        }
        closedir(d);
    });
    for (auto &[key, n] : waiting) if (auto it = owners.find(key); it != owners.end()) bytesOf[it->second] += n;
    waiting.clear();
}
static void packet(const unsigned char *p, ssize_t got, ssize_t full, bool out)
{
    if (got < 20) return;
    unsigned proto, head;
    if (p[0] >> 4 == 4) {
        proto = p[9]; head = (p[0] & 15) * 4;
        if (((p[6] & 31) << 8 | p[7]) != 0) return;     // a later piece of a split packet has no port in it
    } else if (p[0] >> 4 == 6 && got >= 40) { proto = p[6]; head = 40; }
    else return;
    if ((proto != 6 && proto != 17) || got < ssize_t(head + 4)) return;
    const unsigned char *q = p + head + (out ? 0 : 2);
    const unsigned key = proto << 16 | unsigned(q[0]) << 8 | q[1];
    if (auto it = owners.find(key); it != owners.end()) bytesOf[it->second] += full; else waiting[key] += full;
}
int runHelper()
{
    if (geteuid() != 0) { fputs("This part needs root.\n", stderr); return 1; }
    const int s = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(ETH_P_ALL));
    if (s < 0) { perror("Can't watch the network"); return 1; }
    int size = 8 << 20; setsockopt(s, SOL_SOCKET, SO_RCVBUFFORCE, &size, sizeof size);
    std::string rapl;
    for (int i = 0; i < 8 && rapl.empty(); ++i) {
        const std::string p = "/sys/class/powercap/intel-rapl:" + std::to_string(i);
        if (access((p + "/energy_uj").c_str(), R_OK) == 0) rapl = p + "/energy_uj";
    }
    findOwners();
    auto now = [] { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return u64(t.tv_sec) * 1000 + t.tv_nsec / 1000000; };
    u64 next = now();
    for (;;) {
        const u64 t = now();
        if (t >= next) {
            next = t + 1000;
            findOwners();
            printf("t %llu\n", t);
            for (auto &[pid, n] : bytesOf) printf("n %d %llu\n", pid, n);
            pids([](int pid, const std::string &base) {
                FILE *f = fopen((base + "/io").c_str(), "re");
                if (!f) return;
                char line[96]; u64 total = 0, v;
                while (fgets(line, sizeof line, f)) if (sscanf(line, "read_bytes: %llu", &v) == 1 || sscanf(line, "write_bytes: %llu", &v) == 1) total += v;
                fclose(f);
                printf("i %d %llu\n", pid, total);
            });
            if (!rapl.empty()) printf("e %llu\n", readNumber(rapl));
            puts(".");
            if (fflush(stdout) != 0) return 0;
        }
        pollfd p[2] = {{s, POLLIN, 0}, {0, POLLIN, 0}};
        const u64 after = now();
        poll(p, 2, next > after ? int(next - after) : 0);
        if (p[1].revents) { char c[16]; if (read(0, c, sizeof c) <= 0) return 0; }
        for (int i = 0; i < 4096; ++i) {
            unsigned char buf[128]; sockaddr_ll from; socklen_t len = sizeof from;
            const ssize_t n = recvfrom(s, buf, sizeof buf, MSG_TRUNC, reinterpret_cast<sockaddr *>(&from), &len);
            if (n < 0) break;
            if (from.sll_hatype != ARPHRD_LOOPBACK) packet(buf, n < 128 ? n : 128, n, from.sll_pkttype == PACKET_OUTGOING);
        }
    }
}
