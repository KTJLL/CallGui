#ifndef LOGGER_H
#define LOGGER_H

#include <stdio.h>
#include <stdarg.h>
#include <time.h>

class Logger {
public:
    // 级别按严重程度递增
    enum Level {
        LEVEL_DEBUG = 0,
        LEVEL_INFO  = 1,
        LEVEL_WARN  = 2,
        LEVEL_ERROR = 3
    };

    // 设置 verbose 级别：低于该级别的日志不打印
    static void  setVerbose(Level lvl) { verboseRef() = lvl; }
    static Level getVerbose()          { return verboseRef(); }

    static void debug(const char* module, const char* fmt, ...) {
        if (LEVEL_DEBUG < verboseRef()) return;
        va_list args; va_start(args, fmt);
        vlog(LEVEL_DEBUG, module, fmt, args);
        va_end(args);
    }

    static void info(const char* module, const char* fmt, ...) {
        if (LEVEL_INFO < verboseRef()) return;
        va_list args; va_start(args, fmt);
        vlog(LEVEL_INFO, module, fmt, args);
        va_end(args);
    }

    static void warn(const char* module, const char* fmt, ...) {
        if (LEVEL_WARN < verboseRef()) return;
        va_list args; va_start(args, fmt);
        vlog(LEVEL_WARN, module, fmt, args);
        va_end(args);
    }

    static void error(const char* module, const char* fmt, ...) {
        if (LEVEL_ERROR < verboseRef()) return;
        va_list args; va_start(args, fmt);
        vlog(LEVEL_ERROR, module, fmt, args);
        va_end(args);
    }

private:
    // 函数内静态变量：头文件方式使用也不会 ODR 冲突
    static Level& verboseRef() {
        static Level lvl = LEVEL_INFO;
        return lvl;
    }

    static void vlog(Level level, const char* module, const char* fmt, va_list args) {
        static const char* names[] = { "DEBUG", "INFO", "WARN", "ERROR" };

        // 时间戳，如果不需要可以整段删除
        time_t now = time(NULL);
        struct tm* t = localtime(&now);
        char timebuf[32];
        if (t) {
            strftime(timebuf, sizeof(timebuf), "%Y-%m-%d %H:%M:%S", t);
        } else {
            timebuf[0] = '\0';
        }

        printf("[%s][%s][%s] ", timebuf, names[level], module);
        vprintf(fmt, args);
        printf("\n");
    }
};

#endif // LOGGER_H