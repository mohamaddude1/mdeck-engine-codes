// SPDX-License-Identifier: MPL-2.0
/* Direct HSFZ transport: this app is its own tester (0xF4) on a TCP
 * socket to the central gateway, port 6801, so one package reaches
 * all 36 ECUs with no bridge diag policy cap (12 rules / 160 chars
 * is why the bridge route needed 5 split packages).
 *
 * Finding the gateway, in order:
 *   1. UDP 6811 vehicle-ident discovery (broadcast + unicast to each
 *      fallback): a DIAGADR10 reply's source IP goes first, other
 *      ident replies after it. NOTE: the head unit packet filter
 *      blocks UDP 6811 on dwc0 (Manager engine-diagnostics.md), so
 *      discovery may legitimately hear nothing in the car.
 *   2. Fallback hosts: gateway-ip.txt (set by main, the file other
 *      head-unit tools read), 192.168.16.105 (a common ENET
 *      adapter address), 169.254.16.117, 169.254.21.3 (the usual
 *      gateway link-local).
 * A candidate is accepted when it answers tester-present to the
 * gateway 0x10, else to DME 0x12; a host that merely connects is
 * kept only as a last resort and logged unvalidated.
 *
 * Honest limit (unproven until the car): on G-series the gateway
 * Ethernet is off while the OBD port is empty and the in-car side
 * refused TCP 6801 on the Manager G31, so this route may need an
 * ENET cable/adapter plugged into OBD to wake the gateway switch.
 * When no gateway answers, main falls back to the bridge diag
 * subset in the signed policy; the app stays one package either way.
 *
 * One exchange at a time (the worker thread serialises). Alive
 * checks are answered inline; NRC 0x78 response-pending re-arms the
 * deadline; a dead socket returns kNoRoute and the next request
 * reconnects. Clear is gated by the parked callback before a byte
 * is sent. POSIX sockets only (QNX -lsocket is already linked). */
#ifndef MDECK_CLEAR_HSFZ_TRANSPORT_HPP
#define MDECK_CLEAR_HSFZ_TRANSPORT_HPP
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "hsfz.hpp"

namespace mdeck {
namespace clear {

inline uint64_t hsfz_now_ms() {
  struct timeval tv;
  gettimeofday(&tv, NULL);
  return static_cast<uint64_t>(tv.tv_sec) * 1000 + tv.tv_usec / 1000;
}

struct HsfzTransport : Transport {
  // Config (tests override ports/hosts; car defaults are the task's).
  char extra_host[64];       // gateway-ip.txt, "" when none
  uint16_t tcp_port;
  uint16_t udp_port;
  bool discover;
  int connect_ms;            // per candidate
  int discovery_ms;
  // Parked gate for clear: return true to allow. May be NULL.
  bool (*parked_ok)(void* ctx);
  void* parked_ctx;
  void (*log_fn)(void* ctx, const char* msg);
  void* log_ctx;

  int fd;                    // TCP socket, -1 when down
  char host[64];             // connected host, "" when down
  bool validated;            // answered tester-present
  char last_host[64];        // last host that connected (fast reconnect,
                             // no re-discovery after a timeout close)
  bool last_validated;
  uint8_t rx[8192];          // stream reassembly (frames can split)
  size_t rx_used;

  HsfzTransport()
      : tcp_port(kHsfzTcpPort), udp_port(kHsfzUdpPort), discover(true),
        connect_ms(1500), discovery_ms(900), parked_ok(NULL),
        parked_ctx(NULL), log_fn(NULL), log_ctx(NULL), fd(-1),
        validated(false), last_validated(false), rx_used(0) {
    extra_host[0] = 0; host[0] = 0; last_host[0] = 0;
  }
  ~HsfzTransport() { close_link(); }
  bool connected() const { return fd >= 0; }

  void log(const char* fmt, const char* a) {
    if (!log_fn) return;
    char buf[192];
    snprintf(buf, sizeof(buf), fmt, a);
    log_fn(log_ctx, buf);
  }
  void close_link() {
    if (fd >= 0) close(fd);
    fd = -1; host[0] = 0; validated = false; rx_used = 0;
  }

  // Candidate hosts in try order; returns count (<= cap).
  int candidates(char out[][64], int cap) {
    int n = 0;
    if (discover) n += discover_hosts(out + n, cap - n);
    const char* fixed[4] = {extra_host, "192.168.16.105",
                            "169.254.16.117", "169.254.21.3"};
    for (int i = 0; i < 4 && n < cap; ++i) {
      if (!fixed[i][0]) continue;
      bool dup = false;
      for (int k = 0; k < n; ++k) dup = dup || !strcmp(out[k], fixed[i]);
      if (!dup) snprintf(out[n++], 64, "%s", fixed[i]);
    }
    return n;
  }

  // UDP 6811 ident: broadcast + unicast to fallbacks. DIAGADR10
  // reply first, then other ident replies. Returns hosts found.
  int discover_hosts(char out[][64], int cap) {
    if (cap <= 0) return 0;
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
    uint8_t req[8];
    const size_t req_n = hsfz_build_ident(req, sizeof(req));
    const char* targets[4] = {"255.255.255.255", "192.168.16.105",
                              "169.254.16.117", "169.254.21.3"};
    for (int i = 0; i < 4; ++i) {
      struct sockaddr_in a;
      memset(&a, 0, sizeof(a));
      a.sin_family = AF_INET;
      a.sin_port = htons(udp_port);
      a.sin_addr.s_addr = inet_addr(targets[i]);
      sendto(s, req, req_n, 0, reinterpret_cast<struct sockaddr*>(&a),
             sizeof(a));
    }
    if (extra_host[0]) {
      struct sockaddr_in a;
      memset(&a, 0, sizeof(a));
      a.sin_family = AF_INET;
      a.sin_port = htons(udp_port);
      a.sin_addr.s_addr = inet_addr(extra_host);
      sendto(s, req, req_n, 0, reinterpret_cast<struct sockaddr*>(&a),
             sizeof(a));
    }
    // sendto failures (packet filter on dwc0 blocks UDP 6811) are
    // expected in the car: discovery just hears nothing and the
    // fallback hosts are tried next.
    char found[6][64];
    int found_addr[6];
    int nf = 0;
    const uint64_t deadline = hsfz_now_ms() + discovery_ms;
    while (hsfz_now_ms() < deadline && nf < 6) {
      fd_set rf;
      FD_ZERO(&rf);
      FD_SET(s, &rf);
      struct timeval tv;
      const uint64_t left = deadline - hsfz_now_ms();
      tv.tv_sec = static_cast<long>(left / 1000);
      tv.tv_usec = static_cast<long>((left % 1000) * 1000);
      if (select(s + 1, &rf, NULL, NULL, &tv) <= 0) break;
      uint8_t buf[1024];
      struct sockaddr_in from;
      socklen_t fl = sizeof(from);
      const ssize_t r = recvfrom(s, buf, sizeof(buf), 0,
          reinterpret_cast<struct sockaddr*>(&from), &fl);
      if (r < 6) continue;
      HsfzFrame f;
      if (hsfz_parse(buf, static_cast<size_t>(r), &f) != 1 ||
          f.ctrl != 0x0011) continue;
      char ip[64];
      snprintf(ip, sizeof(ip), "%s", inet_ntoa(from.sin_addr));
      bool dup = false;
      for (int k = 0; k < nf; ++k) dup = dup || !strcmp(found[k], ip);
      if (dup) continue;
      snprintf(found[nf], 64, "%s", ip);
      found_addr[nf] = hsfz_ident_addr(buf, static_cast<size_t>(r));
      ++nf;
    }
    close(s);
    int n = 0;
    for (int pass = 0; pass < 2 && n < cap; ++pass)
      for (int i = 0; i < nf && n < cap; ++i)
        if ((found_addr[i] == 0x10) == (pass == 0))
          snprintf(out[n++], 64, "%s", found[i]);
    if (n) log("hsfz discovery: gateway candidate %s", out[0]);
    return n;
  }

  bool tcp_connect(const char* ip) {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    const int flags = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, flags | O_NONBLOCK);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(tcp_port);
    a.sin_addr.s_addr = inet_addr(ip);
    if (a.sin_addr.s_addr == INADDR_NONE) { close(s); return false; }
    int rc = connect(s, reinterpret_cast<struct sockaddr*>(&a), sizeof(a));
    if (rc != 0 && errno == EINPROGRESS) {
      fd_set wf;
      FD_ZERO(&wf);
      FD_SET(s, &wf);
      struct timeval tv;
      tv.tv_sec = connect_ms / 1000;
      tv.tv_usec = (connect_ms % 1000) * 1000;
      rc = select(s + 1, NULL, &wf, NULL, &tv) > 0 ? 0 : -1;
      int err = 0;
      socklen_t el = sizeof(err);
      if (rc == 0 &&
          (getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err))
        rc = -1;
    }
    if (rc != 0) { close(s); return false; }
    fcntl(s, F_SETFL, flags);
    int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    // Fail-safe: a stalled gateway must never wedge the worker in a
    // blocking send/recv. select() bounds recv waits; these bound the
    // syscalls themselves (send_all retries only on EINTR).
    struct timeval sto;
    sto.tv_sec = 3; sto.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &sto, sizeof(sto));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &sto, sizeof(sto));
    fd = s;
    rx_used = 0;
    snprintf(host, sizeof(host), "%s", ip);
    return true;
  }

  bool send_all(const uint8_t* buf, size_t n) {
    size_t sent = 0;
    while (sent < n) {
      const ssize_t w = send(fd, buf + sent, n - sent, 0);
      if (w <= 0) { if (errno == EINTR) continue; return false; }
      sent += static_cast<size_t>(w);
    }
    return true;
  }

  // One UDS exchange on the open socket. Answer UDS (without the
  // source/tester bytes) into out. NRC 0x78 extends the deadline
  // (2500 ms per pending, 15 s hard cap); alive checks answered.
  int exchange(uint8_t ecu, const uint8_t* uds, size_t uds_n,
               uint8_t* out, size_t cap, size_t* size, int timeout_ms) {
    *size = 0;
    uint8_t frame[64];
    const size_t fn = hsfz_build_diag(frame, sizeof(frame), ecu, uds, uds_n);
    if (!fn || !send_all(frame, fn)) { close_link(); return kNoRoute; }
    const uint8_t svc = uds[0];
    uint64_t deadline = hsfz_now_ms() + timeout_ms;
    const uint64_t hard = hsfz_now_ms() + 15000;
    for (;;) {
      // Hard cap even under alive-check / response-pending spam:
      // those `continue` paths must not outlive it. On any timeout
      // the link is closed so a late answer can never be consumed
      // as the next request's reply (e.g. pre-clear codes answering
      // the mandatory post-clear re-read); the next request
      // reconnects straight to last_host without re-discovery.
      if (hsfz_now_ms() >= hard) { close_link(); return kTimeout; }
      // Consume any complete frame already buffered.
      HsfzFrame f;
      const int pr = hsfz_parse(rx, rx_used, &f);
      if (pr < 0) { close_link(); return kMalformed; }
      if (pr == 1) {
        const uint16_t ctrl = f.ctrl;
        uint8_t payload[4100];
        const size_t pn = f.size < sizeof(payload) ? f.size
                                                   : sizeof(payload);
        memcpy(payload, f.payload, pn);
        const size_t total = f.total;
        memmove(rx, rx + total, rx_used - total);
        rx_used -= total;
        if (ctrl == 0x0012) {  // alive check: answer at once
          uint8_t reply[16];
          const size_t rn = hsfz_build_alive_reply(reply, sizeof(reply));
          if (!send_all(reply, rn)) { close_link(); return kNoRoute; }
          continue;
        }
        if (ctrl >= 0x0040 && ctrl <= 0x0045)
          return hsfz_error_status(ctrl);
        if (ctrl != 0x0001 || pn < 3) continue;  // not diagnostic
        if (payload[0] != ecu) continue;         // someone else's
        const uint8_t* ans = payload + 2;
        const size_t an = pn - 2;
        if (ans[0] == 0x7F && an >= 3 && ans[1] == svc &&
            ans[2] == 0x78) {  // response pending: wait longer
          const uint64_t ext = hsfz_now_ms() + 2500;
          deadline = ext < hard ? ext : hard;
          continue;
        }
        if (ans[0] != static_cast<uint8_t>(svc + 0x40) &&
            !(ans[0] == 0x7F && an >= 2 && ans[1] == svc))
          continue;  // stale/unrelated answer
        const size_t n = an < cap ? an : cap;
        memcpy(out, ans, n);
        *size = n;
        return kOk;
      }
      const uint64_t now = hsfz_now_ms();
      if (now >= deadline) { close_link(); return kTimeout; }
      if (rx_used == sizeof(rx)) { close_link(); return kMalformed; }
      fd_set rf;
      FD_ZERO(&rf);
      FD_SET(fd, &rf);
      struct timeval tv;
      const uint64_t left = deadline - now;
      tv.tv_sec = static_cast<long>(left / 1000);
      tv.tv_usec = static_cast<long>((left % 1000) * 1000);
      const int sr = select(fd + 1, &rf, NULL, NULL, &tv);
      if (sr < 0 && errno == EINTR) continue;
      if (sr <= 0) { close_link(); return kTimeout; }
      const ssize_t r = recv(fd, rx + rx_used, sizeof(rx) - rx_used, 0);
      if (r <= 0) { close_link(); return kNoRoute; }
      rx_used += static_cast<size_t>(r);
    }
  }

  // Connect + validate (tester-present 0x10, else 0x12). A merely
  // connecting host is a last resort. True when a socket is open.
  bool connect_gateway() {
    if (fd >= 0) return true;
    // Fast reconnect to the host that worked before (the common path
    // after a timeout close): no discovery, no re-validation.
    if (last_host[0] && tcp_connect(last_host)) {
      validated = last_validated;
      return true;
    }
    last_host[0] = 0;
    char cand[8][64];
    const int n = candidates(cand, 8);
    char last_resort[64] = "";
    // Overall budget: discovery + every candidate must not stall a
    // scan (or outlive a 30 s heartbeat Beat) when nothing answers.
    const uint64_t budget_end = hsfz_now_ms() + 10000;
    for (int i = 0; i < n; ++i) {
      if (hsfz_now_ms() >= budget_end) {
        log("hsfz: connect budget spent, giving up%s", "");
        break;
      }
      if (!tcp_connect(cand[i])) {
        { char tmp[64]; memcpy(tmp, cand[i], sizeof(tmp));
          log("hsfz: no TCP answer from %s", tmp); }
        continue;
      }
      uint8_t ans[32]; size_t asz = 0;
      const uint8_t tp[2] = {0x3E, 0x00};
      int st = exchange(0x10, tp, 2, ans, sizeof(ans), &asz, 1200);
      if (st == kTimeout) {
        // Timeout closed the link (stale-answer guard). A host that
        // connects but ignores tester-present is still a last resort;
        // reconnect once to try the DME before giving up on it.
        memcpy(last_resort, cand[i], sizeof(last_resort));
        if (hsfz_now_ms() < budget_end && tcp_connect(cand[i]))
          st = exchange(0x12, tp, 2, ans, sizeof(ans), &asz, 1500);
        if (st == kTimeout) memcpy(last_resort, cand[i],
                                   sizeof(last_resort));
      }
      if (st == kOk) {
        validated = true;
        snprintf(last_host, sizeof(last_host), "%s", host);
        last_validated = true;
        log("hsfz: gateway validated at %s", host);
        return true;
      }
      if (fd >= 0) {  // connected but silent: remember, keep looking
        memcpy(last_resort, cand[i], sizeof(last_resort));
        close_link();
      }
    }
    if (last_resort[0] && tcp_connect(last_resort)) {
      validated = false;
      snprintf(last_host, sizeof(last_host), "%s", host);
      last_validated = false;
      log("hsfz: using unvalidated host %s (no tester-present answer)",
          host);
      return true;
    }
    log("hsfz: no gateway reachable%s", "");
    return false;
  }

  int request(uint8_t ecu, const uint8_t* uds, size_t uds_n,
              uint8_t* out, size_t cap, size_t* size, int timeout_ms) {
    *size = 0;
    if (fd < 0 && !connect_gateway()) return kNoRoute;
    return exchange(ecu, uds, uds_n, out, cap, size, timeout_ms);
  }

  // 19 02 mask -> 4-byte records (59 02 <availMask> records...).
  int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
            size_t* size, uint8_t* nrc) {
    *size = 0; *nrc = 0;
    const uint8_t req[3] = {0x19, 0x02, mask};
    uint8_t ans[4096]; size_t asz = 0;
    const int st = request(ecu, req, 3, ans, sizeof(ans), &asz, 2500);
    if (st != kOk) return st;
    if (asz >= 3 && ans[0] == 0x7F) { *nrc = ans[2]; return kOk; }
    if (asz < 3 || ans[0] != 0x59 || ans[1] != 0x02) return kMalformed;
    const size_t n = asz - 3 < cap ? asz - 3 : cap;
    memcpy(out, ans + 3, n);
    *size = n;
    return kOk;
  }
  // 14 FF FF FF, parked gate first: nothing is sent while moving.
  int clear(uint8_t ecu, uint8_t* nrc) {
    *nrc = 0;
    if (parked_ok && !parked_ok(parked_ctx)) return kNotParked;
    const uint8_t req[4] = {0x14, 0xFF, 0xFF, 0xFF};
    uint8_t ans[64]; size_t asz = 0;
    const int st = request(ecu, req, 4, ans, sizeof(ans), &asz, 4000);
    if (st != kOk) return st;
    if (asz >= 3 && ans[0] == 0x7F) *nrc = ans[2];
    else if (asz < 1 || ans[0] != 0x54) return kMalformed;
    return kOk;
  }
  // 22 did -> data after 62 <did>.
  int read(uint8_t ecu, uint16_t did, uint8_t* out, size_t cap,
           size_t* size, uint8_t* nrc) {
    *size = 0; *nrc = 0;
    const uint8_t req[3] = {0x22, static_cast<uint8_t>(did >> 8),
                            static_cast<uint8_t>(did)};
    uint8_t ans[512]; size_t asz = 0;
    const int st = request(ecu, req, 3, ans, sizeof(ans), &asz, 2000);
    if (st != kOk) return st;
    if (asz >= 3 && ans[0] == 0x7F) { *nrc = ans[2]; return kOk; }
    if (asz < 3 || ans[0] != 0x62) return kMalformed;
    const size_t n = asz - 3 < cap ? asz - 3 : cap;
    memcpy(out, ans + 3, n);
    *size = n;
    return kOk;
  }
  // 19 04 <DTC> FF freeze-frame snapshot, raw answer kept whole.
  int snapshot(uint8_t ecu, const uint8_t* code, uint8_t* out, size_t cap,
               size_t* size, uint8_t* nrc) {
    *size = 0; *nrc = 0;
    const uint8_t req[6] = {0x19, 0x04, code[0], code[1], code[2], 0xFF};
    uint8_t ans[1024]; size_t asz = 0;
    const int st = request(ecu, req, 6, ans, sizeof(ans), &asz, 3000);
    if (st != kOk) return st;
    if (asz >= 3 && ans[0] == 0x7F) *nrc = ans[2];
    const size_t n = asz < cap ? asz : cap;
    memcpy(out, ans, n);
    *size = n;
    return kOk;
  }
};

}  // namespace clear
}  // namespace mdeck
#endif
