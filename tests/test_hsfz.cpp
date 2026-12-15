// SPDX-License-Identifier: MPL-2.0
/* HSFZ transport tests against a loopback fake gateway: framing,
 * discovery ident (DIAGADR10), alive-check reply, response-pending,
 * gateway error, silent-ECU timeout, parked gate, and the full
 * codes/clear/read/snapshot UDS mapping. No car, no external net. */
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "../src/hsfz_transport.hpp"

using namespace mdeck::clear;
static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
  printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static int g_tcp_port = 0, g_udp_port = 0;
static volatile bool g_alive_seen = false;
static volatile bool g_clear_seen = false;

static void send_frame(int fd, uint16_t ctrl, const uint8_t* p, size_t n) {
  uint8_t buf[1024];
  const size_t total = hsfz_build(buf, sizeof(buf), ctrl, p, n);
  send(fd, buf, total, 0);
}
static void send_diag(int fd, uint8_t src, const uint8_t* uds, size_t n) {
  uint8_t p[600];
  p[0] = src; p[1] = kTester;
  memcpy(p + 2, uds, n);
  send_frame(fd, 0x0001, p, n + 2);
}

// Fake gateway: answers tester-present, codes, clear, read,
// snapshot; injects an alive check + a 0x78 pending before the DME
// codes answer; 0x43 gets a gateway error; 0x44 stays silent.
static void* gateway(void*) {
  const int ls = socket(AF_INET, SOCK_STREAM, 0);
  int on = 1;
  setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  bind(ls, reinterpret_cast<struct sockaddr*>(&a), sizeof(a));
  listen(ls, 1);
  socklen_t al = sizeof(a);
  getsockname(ls, reinterpret_cast<struct sockaddr*>(&a), &al);
  g_tcp_port = ntohs(a.sin_port);
  // Accept loop: the transport closes the link on timeout (stale-
  // answer guard) and reconnects, so serve connections sequentially.
  for (;;) {
  const int fd = accept(ls, NULL, NULL);
  if (fd < 0) break;
  uint8_t buf[8192];
  size_t used = 0;
  for (;;) {
    const ssize_t r = recv(fd, buf + used, sizeof(buf) - used, 0);
    if (r <= 0) break;
    used += static_cast<size_t>(r);
    HsfzFrame f;
    while (hsfz_parse(buf, used, &f) == 1) {
      const uint16_t ctrl = f.ctrl;
      uint8_t p[600];
      const size_t pn = f.size < sizeof(p) ? f.size : sizeof(p);
      memcpy(p, f.payload, pn);
      memmove(buf, buf + f.total, used - f.total);
      used -= f.total;
      if (ctrl == 0x0013) { g_alive_seen = true; continue; }
      if (ctrl != 0x0001 || pn < 3) continue;
      CHECK(p[0] == kTester);
      const uint8_t ecu = p[1];
      const uint8_t* uds = p + 2;
      if (uds[0] == 0x3E) {
        const uint8_t ans[2] = {0x7E, 0x00};
        send_diag(fd, ecu, ans, 2);
      } else if (uds[0] == 0x19 && uds[1] == 0x02) {
        CHECK(uds[2] == 0x0C);
        if (ecu == 0x44) continue;  // silent ECU
        if (ecu == 0x43) { send_frame(fd, 0x0043, NULL, 0); continue; }
        if (ecu == 0x12) {
          send_frame(fd, 0x0012, NULL, 0);  // alive check first
          const uint8_t pend[3] = {0x7F, 0x19, 0x78};
          send_diag(fd, ecu, pend, 3);      // response pending
          const uint8_t ans[11] = {0x59, 0x02, 0x0C,
              0x12, 0x03, 0x08, 0x8D, 0x14, 0x00, 0x10, 0x0C};
          send_diag(fd, ecu, ans, sizeof(ans));
        } else {
          const uint8_t ans[3] = {0x59, 0x02, 0x0C};
          send_diag(fd, ecu, ans, 3);
        }
      } else if (uds[0] == 0x14) {
        CHECK(uds[1] == 0xFF && uds[2] == 0xFF && uds[3] == 0xFF);
        g_clear_seen = true;
        const uint8_t ans[1] = {0x54};
        send_diag(fd, ecu, ans, 1);
      } else if (uds[0] == 0x22) {
        const uint8_t ans[7] = {0x62, 0xF1, 0x87, 'P', 'A', 'R', 'T'};
        send_diag(fd, ecu, ans, sizeof(ans));
      } else if (uds[0] == 0x19 && uds[1] == 0x04) {
        CHECK(uds[5] == 0xFF);
        const uint8_t ans[6] = {0x59, 0x04, uds[2], uds[3], uds[4], 0x01};
        send_diag(fd, ecu, ans, sizeof(ans));
      }
    }
  }
  close(fd);
  }
  close(ls);
  return NULL;
}

// Fake discovery responder: one ident reply naming DIAGADR10.
static void* discovery(void*) {
  const int s = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in a;
  memset(&a, 0, sizeof(a));
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  a.sin_port = 0;
  bind(s, reinterpret_cast<struct sockaddr*>(&a), sizeof(a));
  socklen_t al = sizeof(a);
  getsockname(s, reinterpret_cast<struct sockaddr*>(&a), &al);
  g_udp_port = ntohs(a.sin_port);
  struct timeval tv; tv.tv_sec = 3; tv.tv_usec = 0;
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  uint8_t buf[256];
  struct sockaddr_in from;
  socklen_t fl = sizeof(from);
  const ssize_t r = recvfrom(s, buf, sizeof(buf), 0,
      reinterpret_cast<struct sockaddr*>(&from), &fl);
  if (r == 6 && buf[4] == 0x00 && buf[5] == 0x11) {
    const char* payload = "VIN00000000000000;DIAGADR10;MAC001122334455";
    uint8_t reply[256];
    const size_t n = hsfz_build(reply, sizeof(reply), 0x0011,
        reinterpret_cast<const uint8_t*>(payload), strlen(payload));
    sendto(s, reply, n, 0, reinterpret_cast<struct sockaddr*>(&from), fl);
  }
  close(s);
  return NULL;
}

static bool parked_yes(void*) { return true; }
static bool parked_no(void*) { return false; }

int main() {
  // Framing round-trip + malformed/oversize.
  {
    uint8_t buf[64];
    const uint8_t uds[3] = {0x19, 0x02, 0x0C};
    const size_t n = hsfz_build_diag(buf, sizeof(buf), 0x12, uds, 3);
    CHECK(n == 11);
    CHECK(buf[3] == 5 && buf[4] == 0 && buf[5] == 1);
    CHECK(buf[6] == 0xF4 && buf[7] == 0x12);
    HsfzFrame f;
    CHECK(hsfz_parse(buf, 5, &f) == 0);        // need more
    CHECK(hsfz_parse(buf, n, &f) == 1 && f.ctrl == 1 && f.size == 5);
    uint8_t bad[6] = {0x00, 0x02, 0x00, 0x00, 0x00, 0x01};
    CHECK(hsfz_parse(bad, 6, &f) == -1);       // oversize
    const size_t an = hsfz_build_alive_reply(buf, sizeof(buf));
    CHECK(an == 8 && buf[3] == 2 && buf[5] == 0x13 && buf[7] == 0xF4);
    const size_t in = hsfz_build_ident(buf, sizeof(buf));
    CHECK(in == 6 && buf[5] == 0x11);
  }
  // Ident parsing + parked parsing.
  {
    const char* payload = "x;DIAGADR10;y";
    uint8_t buf[128];
    const size_t n = hsfz_build(buf, sizeof(buf), 0x0011,
        reinterpret_cast<const uint8_t*>(payload), strlen(payload));
    CHECK(hsfz_ident_addr(buf, n) == 0x10);
    Parked p;
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":3}", &p);
    CHECK(p.known_parked() && !p.known_moving());
    parked_from_car_data("{\"speedActual\":12}", "{\"gear\":3}", &p);
    CHECK(p.known_moving());
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":5}", &p);
    CHECK(p.known_moving());                   // gear 1
    parked_from_car_data("{\"speedActual\":65535}", NULL, &p);
    CHECK(!p.known_moving() && !p.known_parked());  // unknown
    parked_from_car_data(NULL, "{\"gear\":1}", &p);
    CHECK(!p.known_moving());                  // neutral
  }

  pthread_t gw, disc;
  pthread_create(&gw, NULL, gateway, NULL);
  pthread_create(&disc, NULL, discovery, NULL);
  while (!g_tcp_port || !g_udp_port) usleep(1000);

  HsfzTransport t;
  t.tcp_port = static_cast<uint16_t>(g_tcp_port);
  t.udp_port = static_cast<uint16_t>(g_udp_port);
  t.discovery_ms = 1500;
  snprintf(t.extra_host, sizeof(t.extra_host), "127.0.0.1");
  // Discovery unicast includes extra_host (127.0.0.1 here); some
  // sandboxes block UDP sendto entirely, in which case connect
  // still succeeds via the extra_host fallback - either way the
  // validated host must be the fake gateway.
  CHECK(t.connect_gateway());
  CHECK(t.validated);
  CHECK(strcmp(t.host, "127.0.0.1") == 0);

  uint8_t out[512]; size_t size = 0; uint8_t nrc = 0;
  // Codes with alive-check + response-pending injected.
  CHECK(t.codes(0x12, 0x0C, out, sizeof(out), &size, &nrc) == kOk);
  CHECK(size == 8 && out[0] == 0x12 && out[3] == 0x8D);
  usleep(100000);
  CHECK(g_alive_seen);
  // Clean ECU, gateway-error ECU, silent ECU.
  CHECK(t.codes(0x18, 0x0C, out, sizeof(out), &size, &nrc) == kOk);
  CHECK(size == 0);
  // Gateway error 0x0043 = that ECU no-answer, link stays up, and
  // the next ECU answers on the SAME link (v0.6.0 returned kNoRoute
  // and poisoned the scan into the bridge fallback).
  CHECK(t.codes(0x43, 0x0C, out, sizeof(out), &size, &nrc) == kTimeout);
  CHECK(t.connected());
  CHECK(t.codes(0x18, 0x0C, out, sizeof(out), &size, &nrc) == kOk);
  const uint64_t t0 = hsfz_now_ms();
  CHECK(t.codes(0x44, 0x0C, out, sizeof(out), &size, &nrc) == kTimeout);
  CHECK(hsfz_now_ms() - t0 >= 3500);  // waited the full timeout
  // Timeout closed the link; next request reconnects to last_host
  // without re-discovery and answers normally (no stale reply).
  CHECK(!t.connected());
  CHECK(t.codes(0x18, 0x0C, out, sizeof(out), &size, &nrc) == kOk);
  CHECK(size == 0 && t.connected());
  // Parked gate: blocked clear sends nothing.
  t.parked_ok = &parked_no;
  CHECK(t.clear(0x12, &nrc) == kNotParked);
  CHECK(!g_clear_seen);
  t.parked_ok = &parked_yes;
  CHECK(t.clear(0x12, &nrc) == kOk && nrc == 0);
  CHECK(g_clear_seen);
  // Ident read + freeze-frame snapshot.
  CHECK(t.read(0x12, 0xF187, out, sizeof(out), &size, &nrc) == kOk);
  CHECK(size == 4 && memcmp(out, "PART", 4) == 0);
  const uint8_t code[3] = {0x12, 0x03, 0x08};
  CHECK(t.snapshot(0x12, code, out, sizeof(out), &size, &nrc) == kOk);
  CHECK(size == 6 && out[0] == 0x59 && out[1] == 0x04);
  t.close_link();
  pthread_join(disc, NULL);

  // No gateway anywhere: honest kNoRoute, fast.
  HsfzTransport dead;
  dead.discover = false;
  dead.connect_ms = 300;
  snprintf(dead.extra_host, sizeof(dead.extra_host), "127.0.0.1");
  dead.tcp_port = 9;  // discard port, nothing listening in test env
  CHECK(dead.codes(0x12, 0x0C, out, sizeof(out), &size, &nrc) == kNoRoute);

  // Tester rotation: gateway refuses F4 (HSFZ 0x0040), accepts F5.
  {
    // Reuse the fake gateway: it answers any tester, so simulate
    // refusal by checking the error mapping + builder tester byte.
    CHECK(hsfz_error_status(0x0043) == kTimeout);
    CHECK(hsfz_error_status(0x0040) == kBusy);
    CHECK(hsfz_error_status(0x0045) == kBusy);
    uint8_t buf[64]; const uint8_t uds[2] = {0x3E, 0x00};
    const size_t n = hsfz_build_diag(buf, sizeof(buf), 0x10, uds, 2, 0xF5);
    CHECK(n == 10 && buf[6] == 0xF5 && buf[7] == 0x10);
  }
  // Silent host is not kept as an unvalidated gateway when
  // validation is required, and last_error says why.
  {
    HsfzTransport dead;
    dead.discover = false;
    dead.connect_ms = 300;
    dead.wake_rounds = 1;
    dead.budget_ms = 4000;
    dead.require_validated = true;
    snprintf(dead.extra_host, sizeof(dead.extra_host), "127.0.0.1");
    dead.tcp_port = static_cast<uint16_t>(g_tcp_port);
    // Fake gateway answers TP, so this validates; then close and
    // confirm a dead port fails with a reason instead.
    CHECK(dead.connect_gateway());
    dead.close_link();
    dead.tcp_port = 9;
    dead.last_host[0] = 0;
    CHECK(!dead.connect_gateway());
    CHECK(dead.last_error[0] != 0);
  }

  if (failures) { printf("%d FAILURES\n", failures); return 1; }
  printf("all HSFZ transport tests passed\n");
  return 0;
}
