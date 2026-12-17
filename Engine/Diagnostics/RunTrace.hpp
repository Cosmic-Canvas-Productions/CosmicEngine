#pragma once

#include <Core/Telemetry.hpp>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace cosmic::diagnostics {

// Graphics samples have a single top-level application loop. Bind before
// device creation to cover startup, and flush only after the renderer drains.
inline void runWithTrace(const std::filesystem::path& path, auto run) {
    trace::Recorder recorder(trace::Recorder::maxCapacity);
    trace::Binding bound(recorder);
    if (!path.empty()) {
        if (path.extension()!=".json" || std::filesystem::exists(path) ||
            (!path.parent_path().empty() && !std::filesystem::is_directory(path.parent_path())))
            throw std::invalid_argument("Provide a new .json path in an existing directory for --trace");
        recorder.configure(0,true);
    }
    const auto finish=[&] {
        if (path.empty()) return;
        recorder.configure(1,false);
        const auto text=trace::json(recorder,0,trace::Recorder::maxCapacity);
        std::ofstream output;
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output.open(path,std::ios::binary | std::ios::noreplace);
        output.write(text.data(),std::streamsize(text.size()));
        output.close();
    };
    try { run(); }
    catch (...) {
        try { finish(); }
        catch (...) { std::cerr << "Could not save final diagnostics\n"; }
        throw;
    }
    finish();
}

} // namespace cosmic::diagnostics
