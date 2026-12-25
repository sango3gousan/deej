#include "sync.h"
#include <cassert>

int main() {
    SnapshotGate gate;
    int last = 0;
    auto first = gate.beginRead();
    gate.notify([&] { last = 2; });
    assert(!gate.finishRead(first, [&] { last = 1; }));
    assert(last == 2);
    assert(gate.finishRead(gate.beginRead(), [&] { last = 3; }));
    auto pending = gate.beginRead();
    gate.close();
    gate.notify([&] { last = 4; });
    assert(!gate.finishRead(pending, [&] { last = 5; }));
    assert(last == 3);
}
