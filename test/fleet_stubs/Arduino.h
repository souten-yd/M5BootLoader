#pragma once
#include <cstdarg>
#include <cstdio>
#include <string>
struct FakeSerial {
    std::string last;
    void printf(const char *format, ...) {
        char line[256];
        va_list args;
        va_start(args,format);
        std::vsnprintf(line,sizeof(line),format,args);
        va_end(args);
        last=line;
    }
};
extern FakeSerial Serial;
