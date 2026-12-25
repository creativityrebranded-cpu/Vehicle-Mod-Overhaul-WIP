#pragma once
#include <atomic>
#include <cstdint>

// One writer (the cover thread), read by the existing diagnostic watchdog.
// A single atomic word keeps the stage, start time and signed coordinates together.
namespace cellwatch {
enum class Stage : unsigned { Idle, Probe, Final, Submit };
constexpr std::uint64_t mask=(1ull<<30)-1;
constexpr std::uint64_t Pack(Stage stage,int x,int y,std::uint64_t now){
    return ((now&mask)<<34)|(std::uint64_t(stage)<<32)|((unsigned(x)&65535u)<<16)|(unsigned(y)&65535u);
}
constexpr unsigned Age(std::uint64_t stamp,std::uint64_t now){return unsigned((now-(stamp>>34))&mask);}
constexpr int Axis(std::uint64_t value){return int((value&65535u)^32768u)-32768;}
constexpr const char* Name(std::uint64_t stamp){
    switch(Stage((stamp>>32)&3)){
    case Stage::Probe:return "probe";
    case Stage::Final:return "service_lookup";
    case Stage::Submit:return "preload";
    default:return "idle";
    }
}
#ifndef FVO_RELEASE
inline std::atomic<std::uint64_t> pending{0};
#endif
}
