#include <Assets/TextureTail.hpp>
#include <iostream>

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::invalid_argument("Expected scene and texture tail paths");
        cosmic::cache::TextureTail::bake(argv[1],argv[2]);
        std::cout << "Wrote " << std::filesystem::file_size(argv[2])/1048576.0 << " MiB of resident material data\n";
    } catch (const std::exception& e) {
        std::cerr << "Texture bake failed: " << e.what() << '\n';
        return 1;
    }
}
