// Bounded, transport-independent loop. Request must be independently scoped.
#pragma once
#include "ram_http_response.h"
#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <algorithm>
#include <string_view>
#include <limits>

namespace ramdl {
enum class Signal { Ok, WantRead, WantWrite, PeerClose, Error };
struct Step { Signal signal; size_t size=0; };

// Owns the one session for the duration of the call. The adapter contract is
// nonblocking I/O, bounded wait, fully verified handshake, and no-throw abort.
template<bool Enabled=false, class Client>
bool download(Client &c,std::string_view request,unsigned char *out,size_t size,uint64_t deadline) {
    if constexpr (!Enabled) return false;
    else {
        struct End { Client &c; ~End(){ c.close(); } } end{c};
        if(!out||!size||size>4U*1024*1024||request.empty()||request.size()>2048) return false;
        const auto begin=c.monotonicMs();
        if(begin>=deadline||deadline-begin>15000) return false;
        auto live=[&]() { const auto now=c.monotonicMs(); return now>=begin&&now<deadline; };
        auto again=[&](Signal s) {return live() &&
            (s==Signal::WantRead||s==Signal::WantWrite) && c.wait(s,deadline) && live();};
        bool verified=false;
        while(live()) {
            const auto s=c.handshake();
            if(s==Signal::Ok) { verified=live()&&c.verified(); break; }
            if(!again(s)) return false;
        }
        if(!verified) return false;
        size_t written=0;
        while(written<request.size()&&live()) {
            const auto s=c.write(request.data()+written,request.size()-written);
            if(s.signal==Signal::Ok && s.size && s.size<=request.size()-written) written+=s.size;
            else if(!again(s.signal)) return false;
        }
        if(!live()||written!=request.size()) return false;
        const auto response=std::unique_ptr<ramhttp::Response>(new(std::nothrow) ramhttp::Response(out,size));
        if(!response) return false;
        std::array<unsigned char,1024> chunk{};
        while(live()) {
            const auto s=c.read(chunk.data(),chunk.size());
            if(!live()) return false;
            if(s.signal==Signal::PeerClose) return response->finish(true);
            if(s.signal==Signal::Ok) {
                if(!s.size||s.size>chunk.size()||!response->feed(chunk.data(),s.size)) return false;
            } else if(!again(s.signal)) return false;
        }
        return false;
    }
}
} // namespace ramdl
