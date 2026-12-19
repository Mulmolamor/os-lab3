#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

void format_now_time(char *buf, size_t size);
int64_t mono_ms();
void sleep_ms(int64_t ms);
int64_t my_pid();
std::string self_path();
