// Source-only decoder for one authenticated connection. No network or storage.
#pragma once
#include <cstddef>
#include <string_view>
#include <limits>

namespace ramhttp {
enum class Mode { Header, Body, Complete, Rejected };

class Response {
    static constexpr size_t maxHeader=8192;
    char header_[maxHeader]{};
    size_t head_=0, used_=0, expected_;
    unsigned char *out_;
    Mode state_=Mode::Header;

    static constexpr char lower(char c) {
        return c>='A' && c<='Z' ? static_cast<char>(c+'a'-'A') : c;
    }
    static bool equals(std::string_view a,std::string_view b) {
        if (a.size()!=b.size()) return false;
        for(size_t i=0;i<a.size();++i) if(lower(a[i])!=b[i]) return false;
        return true;
    }
    static std::string_view trim(std::string_view s) {
        while (!s.empty() && (s.front()==' '||s.front()=='\t')) s.remove_prefix(1);
        while (!s.empty() && (s.back()==' '||s.back()=='\t')) s.remove_suffix(1);
        return s;
    }
    bool metadata() {
        constexpr std::string_view crlf="\r\n";
        std::string_view h(header_,head_);
        const auto end=h.find(crlf);
        if (end==h.npos) return false;
        const auto s=h.substr(0,end);
        if (s.size()<13 || (s.substr(0,13)!="HTTP/1.1 200 " && s.substr(0,13)!="HTTP/1.0 200 ")) return false;
        for(unsigned char c:s) if(c<32 || c>=127) return false;
        h.remove_prefix(end+2);
        bool length=false, coding=false;
        while(h!=crlf) {
            const auto stop=h.find(crlf);
            if(stop==h.npos || !stop) return false;
            const auto line=h.substr(0,stop);
            h.remove_prefix(stop+2);
            const auto colon=line.find(':');
            if(colon==line.npos || !colon) return false;
            const auto name=line.substr(0,colon);
            for(char c:name) {
                const auto n=lower(c);
                if (!((n>='a'&&n<='z')||(n>='0'&&n<='9')||c=='-')) return false;
            }
            const auto raw=line.substr(colon+1);
            for(unsigned char c:raw) if((c<32 && c!=9)||c>=127) return false;
            const auto value=trim(raw);
            if (equals(name,"content-length")) {
                if(length || value.empty()) return false;
                size_t n=0;
                for(char c:value) {
                    if(c<'0'||c>'9'||n>(std::numeric_limits<size_t>::max()-unsigned(c-'0'))/10) return false;
                    n=10*n+unsigned(c-'0');
                }
                if(n!=expected_) return false;
                length=true;
            } else if(equals(name,"content-encoding")) {
                if(coding || !equals(value,"identity")) return false;
                coding=true;
            } else if(equals(name,"transfer-encoding")||equals(name,"location")||
                      equals(name,"content-range")||equals(name,"trailer")||equals(name,"upgrade")) {
                return false;
            }
        }
        return length;
    }
    bool reject() { state_=Mode::Rejected; return false; }
public:
    // Span belongs exclusively to the caller until completion. A rejection never authorizes execution.
    explicit Response(unsigned char *out, size_t exact):expected_(exact),out_(out) {
        if(!out || !exact || exact>4U*1024*1024) reject();
    }
    Mode state() const {return state_;}
    bool feed(const unsigned char *p,size_t count) {
        if(state_==Mode::Rejected || (count && !p)) return reject();
        for(size_t i=0;i<count;++i) {
            if(state_==Mode::Header) {
                if(head_==maxHeader) return reject();
                header_[head_++]=static_cast<char>(p[i]);
                if(head_>=4 && std::string_view(header_+head_-4,4)=="\r\n\r\n") {
                    if(!metadata()) return reject();
                    state_=Mode::Body;
                }
            } else if(state_==Mode::Body && used_<expected_) {
                out_[used_++]=p[i];
            } else {
                return reject();
            }
        }
        return true;
    }
    // Caller must establish bounded, authenticated TLS close_notify, never bare TCP EOF.
    bool finish(bool authenticatedClose) {
        if(state_!=Mode::Body || !authenticatedClose || used_!=expected_) return reject();
        state_=Mode::Complete;
        return true;
    }
};
} // namespace ramhttp
