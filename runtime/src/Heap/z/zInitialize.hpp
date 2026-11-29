#pragma once
#include <cstdarg>
#include <cstddef>
namespace MapleRuntime {
class ZBarrierSet;
class ZInitializer {
public:
    explicit ZInitializer(ZBarrierSet* barrier_set);
};
class ZInitialize {
public:
    static constexpr size_t ErrorMessageLength = 256;
    static void initialize(ZBarrierSet* barrier_set);
    static void register_error(bool debug, const char* error_msg);
    __attribute__((format(printf, 1, 2))) static void error(const char* msg_format, ...);
    static void finish();
    static bool had_error();
    static const char* error_message();
private:
    static char _error_message[ErrorMessageLength];
    static bool had_error_flag;
    static bool finished;
};
}
