#include "media/VirtualDisplayPolicy.h"
#include <cstdio>
#include <string>

static int failures = 0;
static void expect(const std::string& actual, const std::string& wanted) {
    if (actual == wanted) return;
    std::fprintf(stderr, "expected `%s`, got `%s`\n", wanted.c_str(), actual.c_str());
    ++failures;
}

int main() {
    using tv::vdd::policy::gpuXmlName;
    expect(gpuXmlName(""), "default");
    expect(gpuXmlName("NVIDIA GeForce RTX 4070 Ti"), "NVIDIA GeForce RTX 4070 Ti");
    expect(gpuXmlName("A&B <x>"), "A&amp;B &lt;x&gt;");
    return failures ? 1 : 0;
}
