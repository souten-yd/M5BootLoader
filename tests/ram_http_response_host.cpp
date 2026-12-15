#include "../os/ram_http_response.h"
#include <array>
#include <cassert>
#include <string>
using namespace std::literals;

static bool run(std::string_view wire,size_t step,bool close=true) {
    std::array<unsigned char,5> out{88,0,0,0,99};
    ramhttp::Response r(out.data()+1,3);
    bool ok=true;
    for(size_t i=0;i<wire.size() && ok;i+=step) {
        const auto part=wire.substr(i,step);
        ok=r.feed(reinterpret_cast<const unsigned char*>(part.data()),part.size());
    }
    if(ok) ok=r.finish(close);
    assert(out.front()==88 && out.back()==99);
    if(ok) assert((out==std::array<unsigned char,5>{88,'a','b','c',99}));
    return ok;
}

int main() {
    const auto good="HTTP/1.1 200 OK\r\ncontent-length: 3\r\ncontent-encoding: identity\r\n\r\nabc"s;
    for(size_t split=1;split<=good.size();++split) assert(run(good,split));
    const auto prefix="HTTP/1.1 200 OK\r\nContent-Length: 3\r\n"s;
    for(const auto bad:{"Transfer-Encoding: chunked","Content-Length: 3","Content-Encoding: gzip",
                        " Location: /else","Location: /else","Content-Range: bytes 0-2/3",
                        "Bad : no","X-Unknown: bad\nline","Upgrade: foo"}) {
        assert(!run(prefix+bad+"\r\n\r\nabc",2));
    }
    assert(!run(prefix+"\r\nab",3));
    assert(!run(prefix+"\r\nabcd",999));
    assert(!run(prefix+"\r\nabc",2,false));
    const auto huge=prefix+"X-Pad: "+std::string(9000,'a')+"\r\n\r\nabc";
    assert(!run(huge,123));
    assert(!run("HTTP/1.1 302 Found\r\nContent-Length: 3\r\n\r\nabc",2));
    assert(!run("HTTP/1.1 200 OK\r\nContent-Length: 999999999999999999999\r\n\r\nabc",2));
    assert(!run("HTTP/1.1 200 OK\r\nContent-Length: 3, 3\r\n\r\nabc",2));
}
