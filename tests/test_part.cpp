// SPDX-License-Identifier: MPL-2.0
// Split-part build check: -DMDECK_ECU_PART=N covers exactly its 12 ECUs.
#include <stdio.h>
#include "../src/mock.hpp"
using namespace mdeck::clear;
int main() {
  const int want = MDECK_ECU_PART < 5 ? 8 : 4;
  if (active_count() != want) { printf("active %d want %d\n", active_count(), want); return 1; }
  int prev = -1;
  for (int k = 0; k < want; ++k) {
    const int a = kEcus[active_index(k)].addr;
    if (a <= prev) { printf("not ascending\n"); return 1; }
    prev = a;
  }
  MockTransport m; Engine e; e.init();
  if (scan_all(m, e, NULL, NULL, NULL) != want) return 1;
  printf("part %d: %d ECUs ascending, scan ok, faulted %d\n",
         MDECK_ECU_PART, want, e.faulted_ecus());
  return 0;
}
