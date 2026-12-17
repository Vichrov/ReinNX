#pragma once
#include <string>
#include <vector>
// Immutable blobs. A path may be reopened after the initiating AAsset is closed.
namespace ramfiles {
bool mount();
std::string publish(std::vector<unsigned char>&& bytes);
}
