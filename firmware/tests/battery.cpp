#include "../deej_live4/Battery.h"
#include <cassert>
using namespace deej;

int main() {
  assert(packMv(0) == 0);
  assert(packMv(3228) >= 4199 && packMv(3228) <= 4201);
  for (uint16_t n = 1; n < 4096; ++n) assert(packMv(n) > packMv(uint16_t(n-1)));
  BatteryWarning b;
  for (int i=0; i<10; ++i) b.update(3200, true);
  assert(!b.low);
  b.update(3400, false);
  b.update(3500, false);
  b.update(0, false);
  b.update(3500, false);
  b.update(3500, false);
  assert(!b.low);
  b.update(3500, false);
  assert(b.low);
  for (int i=0; i<10; ++i) b.update(3649, false);
  b.update(3650, false);
  b.update(3650, false);
  assert(b.low);
  b.update(3650, false);
  assert(!b.low);
  for (int i=0; i<3; ++i) b.update(3200, false);
  assert(b.low);
  b.update(3200, true);
  assert(!b.low);
}

