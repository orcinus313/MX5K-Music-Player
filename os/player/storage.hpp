#pragma once
#include <string>
// durable waits until the card has it, which takes seconds on some.
bool replaceFile(const std::string& path, const std::string& contents, bool durable = true);

