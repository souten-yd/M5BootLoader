#include "../os/ram_trust_lifetime.h"
#include <cassert>
using namespace ramtrust;
int main() {
    const VerifiedProfile p={{1800000000,1800000003},1000,22000};
    UtcSpan out;
    LaunchLifetime ok(p);
    assert(ok.claim(1510,16510,out));
    assert(out.earliest==1800000000 && out.latest==1800000019);
    assert(!ok.claim(1510,16510,out) && out.latest==0);
    LaunchLifetime rollback(p);
    assert(!rollback.claim(999, 1200,out));
    assert(!rollback.claim(1000, 1200,out));
    LaunchLifetime expiry(p);
    assert(!expiry.claim(10000,22000,out));
    LaunchLifetime budget(p);
    assert(!budget.claim(1000,16001,out));
    LaunchLifetime inverted(p);
    assert(!inverted.claim(3000,3000,out));
    LaunchLifetime stale({p.received,1000,50000});
    assert(!stale.claim(30000,31001,out));
    LaunchLifetime tooWide({{1800000000,1800000016},1000,22000});
    assert(!tooWide.claim(1000,16000,out));
    LaunchLifetime overflow({{4102444790,4102444799},1000,22000});
    assert(!overflow.claim(1000,2000,out));
}
