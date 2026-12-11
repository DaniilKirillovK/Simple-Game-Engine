#include "Logger.h"
#include <chrono>
#include <iostream>
#include <fstream>
#include <mutex>
#include <thread>

std::ofstream Logger::fileStream;
std::mutex mtx;

Logger& Logger::instance()
{
    static Logger instance;
    return instance;
}

void Logger::log(LogLevel level, const std::string& message, int detailsLevel) 
{
    if (LOG_DETAILS_LEVEL >= detailsLevel)
    {
        std::lock_guard<std::mutex> lock(mtx);

        std::string levelStr;
        switch (level)
        {
        case LogLevel::Info:
            levelStr = "INFO";
            break;
        case LogLevel::Warning:
            levelStr = "WARNING";
            break;
        case LogLevel::Error:
            levelStr = "ERROR";
            break;
        case LogLevel::ResourceManager:
            levelStr = "RESOURCEMANAGER";
            break;
        case LogLevel::ResourceManagerError:
            levelStr = "RESOURCEMANAGER ERROR";
            break;
        }
        auto now = std::chrono::system_clock::now();
        std::time_t t = std::chrono::system_clock::to_time_t(now);
        char timeStr[26];
#ifdef _WIN32
        ctime_s(timeStr, sizeof(timeStr), &t);
#else
        ctime_r(&t, timeStr);
#endif
        timeStr[24] = '\0';

        std::string formatted = "[" + std::string(timeStr) + "] [" + levelStr + "] " + message;
        std::cout << formatted << std::endl;
        if (fileStream.is_open()) 
        {
            fileStream << formatted << std::endl;
        }

        if (g_logCallback) 
        {
            g_logCallback(level, formatted);
        }
    }
}

void Logger::setLogFile(const std::string& filename)
{
    if (fileStream.is_open()) 
    {
        fileStream.close();
    }

    fileStream.open(filename, std::ios::out | std::ios::trunc);

    if (fileStream.is_open())
    {
        LOG_INFO("Log file opened: " + filename);
    }
    else
    {
        LOG_WARNING("Failed to open log file: " + filename);
    }
}

void Logger::setLogCallback(std::function<void(LogLevel, const std::string&)> callback)
{
    std::lock_guard<std::mutex> lock(mtx);
    g_logCallback = callback;
}
