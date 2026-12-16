#include <Diagnostics/Benchmark.hpp>
#include "AllocationProbe.hpp"

#include <array>
#include <iostream>
#include <stdexcept>

namespace {
constexpr size_t frameCount = 8192;

// Simulate a renderer reusing the same storage for different pass names.
// Each stream can have different gaps and fence completion order.
void submit(cosmic::diagnostics::Benchmark& recorder, size_t i) {
    char name[] = "cosmic.benchmark.reused-label.0";
    name[sizeof(name)-2] = char('0' + i%2);
    const std::array<cosmic::PassTiming,3> passes{{
        {name,1.0}, {"cosmic.benchmark.always-present",1.25}, {"cosmic.benchmark.optional",2.0}
    }};
    const auto packet = std::span(passes).first(i%3 == 2 ? 2 : 3);
    if (i%2) recorder.inset(packet);
    recorder.gpu(packet);
    if (!(i%2)) recorder.inset(packet);
}
} // namespace

int main() try {
    try {
        cosmic::diagnostics::Benchmark oversized(65537);
        throw std::runtime_error("Expected bounded benchmark storage");
    } catch (const std::invalid_argument&) {}

    cosmic::diagnostics::Benchmark recorder(frameCount);
    // Allow registering all distinct labels once. Prove the probe is
    // linked and live before enforcing zero allocations on known labels.
    watching = true;
    for (size_t i = 0; i < 2; ++i) submit(recorder,i);
    watching = false;
    if (!allocations || !bytes) throw std::runtime_error("Inactive allocation probe");
    allocations = 0;
    bytes = 0;
    watching = true;
    for (size_t i = 2; i < frameCount; ++i) submit(recorder,i);
    watching = false;
    std::cout << frameCount-2 << " recorded pairs after registration, " << allocations.load()
              << " allocations, " << bytes.load() << " bytes\n";
    return allocations || bytes ? 1 : 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
