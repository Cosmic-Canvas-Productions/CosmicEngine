#include <Assets/Panorama.hpp>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

int main(int argc,char** argv) {
    try {
        if (argc<3 || argc>4 || (argc==4 && std::string_view(argv[3])!="--separate-sun"))
            throw std::runtime_error("Usage: BakeEnvironment panorama.hdr output.cibl [--separate-sun]");
        auto result=cosmic::bakePanorama(std::filesystem::path(argv[1]),argc==4 ? 20.f : 0.f);
        cosmic::writePanorama(result,std::filesystem::path(argv[2]),true);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "Environment import failed: " << e.what() << '\n';
        return 1;
    }
}
