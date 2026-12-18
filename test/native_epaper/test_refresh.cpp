#include "epaper_refresh.h"
#include <cassert>
using namespace epaper;
int main() {
    Policy p;
    assert(p.due(42,Mode::Setup,false,false,false));
    assert(p.full(42,false,false));
    p.committed(100,true);
    assert(!p.due(1099,Mode::Active,true,true,false));
    assert(p.due(4100,Mode::Active,true,true,false));
    assert(!p.due(10000,Mode::Active,true,false,false));
    assert(p.due(30100,Mode::Active,true,false,false));
    assert(p.due(10100,Mode::Heating,true,false,false));
    assert(!p.due(300099,Mode::Idle,true,false,false));
    assert(p.due(300100,Mode::Idle,true,false,false));
    assert(p.due(600100,Mode::Offline,false,false,false));
    assert(!p.due(600100,Mode::Setup,false,false,false));
    for (int i=0;i<10;++i) p.committed(10000+i*30000,false);
    assert(p.full(400000,false,false));
    p.committed(400000,true);
    assert(!p.full(400100,false,false));
    assert(p.full(400100,true,false));
    assert(p.full(2200000,false,false));
    p.committed(0xFFFFFF00u,true);
    assert(!p.due(0x100u,Mode::Active,true,true,false));
    assert(p.due(0x1000u,Mode::Active,true,true,false));
}
