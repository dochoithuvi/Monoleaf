#pragma once
#include <cstdint>
#include <functional>
enum class TaskDomain : uint8_t { Storage };
class TaskExecutor { public: static bool Schedule(std::function<void()> callback, TaskDomain domain); };
