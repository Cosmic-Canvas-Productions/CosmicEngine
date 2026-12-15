#include "Board.hpp"
#include <Core/Paths.hpp>

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <limits>
#include <locale>
#include <cmath>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace lightwell {
namespace {
bool onTable(glm::vec2 point, float radius) {
    return glm::all(glm::lessThanEqual(glm::abs(point) + radius,halfBoard));
}

ObjectId readId(std::istream& line, unsigned number) {
    std::string text;
    ObjectId id{};
    if (line >> text) {
        const auto end = text.data()+text.size();
        const auto parsed = std::from_chars(text.data(),end,id);
        if (parsed.ec == std::errc{} && parsed.ptr == end && id != playerId) return id;
    }
    throw std::runtime_error("Expected a positive object ID at line " + std::to_string(number));
}
} // namespace

std::optional<size_t> Level::targetIndex(ObjectId id) const {
    auto t = std::ranges::find(targets,id,&Target::id);
    if (t == targets.end()) return {};
    return size_t(t-targets.begin());
}

std::optional<glm::vec2> Level::position(ObjectId id) const {
    if (id == playerId) return start;
    if (auto t = targetIndex(id)) return targets[*t].center;
    if (auto p = std::ranges::find(posts,id,&Post::id); p != posts.end()) return p->center;
    return {};
}

void Level::validate() const {
    if (cameras.empty() || targets.empty() || !onTable(start,marbleRadius))
        throw std::runtime_error("Lightwell needs a camera, targets and a valid starting point");
    if (targets.size() > 32 || posts.size() > 64 || cameras.size() > 16)
        throw std::runtime_error("A level can have 32 rings, 64 posts and 16 cameras");
    for (const auto& camera : cameras)
        if (!camera.valid() || !(camera.verticalFovRadians > glm::radians(10.f) &&
              camera.verticalFovRadians < glm::radians(120.f) && glm::length(camera.eye) < 100 &&
              glm::length(camera.target) < 100))
            throw std::runtime_error("Invalid Lightwell camera");
    std::vector<Post> occupied{{start,marbleRadius,playerId}};
    auto place = [&](const Post& item) {
        if (item.id >= nextId) throw std::runtime_error("Object ID exceeds the level counter");
        if (!onTable(item.center,item.radius)) throw std::runtime_error("Object extends outside the play surface");
        for (const auto& other : occupied) {
            if (item.id == other.id) throw std::runtime_error("Duplicate Lightwell object ID");
            if (glm::distance(item.center,other.center) < item.radius + other.radius + .05f)
                throw std::runtime_error("Overlapping Lightwell objects");
        }
        occupied.push_back(item);
    };
    for (auto ring : targets) place({ring.center,targetRadius,ring.id});
    for (auto post : posts) {
        if (!(post.radius >= .06f && post.radius <= .45f))
            throw std::runtime_error("Post radius must be between 0.06 and 0.45 metres");
        place(post);
    }
}

Level Level::load(const std::filesystem::path& path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Missing level " + cosmic::pathToUtf8(path));
    Level level;
    bool start = false;
    std::string line;
    unsigned number = 0, version = 0;
    while (std::getline(file,line)) {
        ++number;
        std::istringstream input(line.substr(0,line.find('#')));
        input.imbue(std::locale::classic());
        std::string kind;
        if (!(input >> kind)) continue;
        auto invalid = [&] { throw std::runtime_error("Invalid Lightwell level at line " + std::to_string(number)); };
        // Migrate old boards in authoring order. Version 2 saves this
        // counter even if a ring is later deleted or its edit is undone.
        auto takeId = [&] { return version == 1 ? level.nextId++ : readId(input,number); };
        if (!version) {
            if (kind != "lightwell" || !(input >> version) || (version != 1 && version != 2)) invalid();
            if (version == 2) level.nextId = readId(input,number);
        } else if (kind == "start" && !start) {
            if (!(input >> level.start.x >> level.start.y)) invalid();
            start = true;
        } else if (kind == "target") {
            Target t{{},takeId()};
            if (!(input >> t.center.x >> t.center.y) || level.targets.size() >= 32) invalid();
            level.targets.push_back(t);
        } else if (kind == "post") {
            Post post{{},0,takeId()};
            if (!(input >> post.center.x >> post.center.y >> post.radius) || level.posts.size() >= 64) invalid();
            level.posts.push_back(post);
        } else if (kind == "camera" || (version == 2 && kind == "camera-radians")) {
            cosmic::CameraPose camera;
            auto& e = camera.eye;
            auto& t = camera.target;
            float fov;
            if (!(input >> e.x >> e.y >> e.z >> t.x >> t.y >> t.z >> fov) || level.cameras.size() >= 16) invalid();
            camera.verticalFovRadians = kind == "camera" ? glm::radians(fov) : fov;
            input >> std::ws;
            auto& up = camera.up;
            if (!input.eof() && !(input >> up.x >> up.y >> up.z)) invalid();
            if (!camera.valid()) invalid();
            level.cameras.push_back(camera);
        } else invalid();
        if (input >> kind) invalid();
    }
    if (file.bad() || !file.eof() || !start) throw std::runtime_error("Incomplete Lightwell level");
    level.validate();
    return level;
}

void Level::saveNew(const std::filesystem::path& path) const {
    validate();
    std::ostringstream data;
    data.imbue(std::locale::classic());
    data << std::setprecision(std::numeric_limits<float>::max_digits10)
         << "# Lightwell 2. Next unused ID follows the version. Positions use metres along X and Z.\n"
         << "lightwell 2 " << nextId << "\nstart " << start.x << ' ' << start.y << '\n';
    for (const auto& t : targets)
        data << "target " << t.id << ' ' << t.center.x << ' ' << t.center.y << '\n';
    for (const auto& p : posts)
        data << "post " << p.id << ' ' << p.center.x << ' ' << p.center.y << ' ' << p.radius << '\n';
    // Store the exact vertical field of view. Degrees remain accepted
    // for hand-authored cameras, including the original board.
    data << "# Eye, look-at, vertical field of view in radians, camera up\n";
    for (const auto& c : cameras)
        data << "camera-radians " << c.eye.x << ' ' << c.eye.y << ' ' << c.eye.z << ' '
             << c.target.x << ' ' << c.target.y << ' ' << c.target.z << ' ' << c.verticalFovRadians
             << ' ' << c.up.x << ' ' << c.up.y << ' ' << c.up.z << '\n';
    if (!data) throw std::runtime_error("Could not encode Lightwell level");
    std::ofstream file(path,std::ios::binary | std::ios::noreplace);
    if (!file) throw std::runtime_error("Cannot create new level " + cosmic::pathToUtf8(path));
    file << data.view();
    file.close();
    if (!file) {
        std::error_code ec;
        std::filesystem::remove(path,ec);
        throw std::runtime_error("Could not finish saving " + cosmic::pathToUtf8(path));
    }
}

void Board::tick(const Level& level, glm::vec2 input) {
    if (reached == level.targets.size()) return;
    constexpr float dt = float(step);
    const auto previous = center;
    const auto target = input * (3.4f / std::max(1.f,glm::length(input)));
    velocity = glm::mix(velocity,target,1-std::exp(-dt*7.5f));
    if (glm::dot(velocity,velocity) < 1e-10f) velocity = {};
    center += velocity * dt;
    auto collide = [&](glm::vec2 n, float depth) {
        center += n*depth;
        velocity -= (1.48f*std::min(glm::dot(velocity,n),0.f))*n;
    };
    for (int pass = 0; pass < 3; ++pass) {
        for (auto post : level.posts) {
            const auto offset = center-post.center;
            const auto distance = glm::length(offset);
            const auto depth = marbleRadius + post.radius - distance;
            if (depth > 0) collide(distance > 1e-6f ? offset/distance : glm::vec2(1,0),depth);
        }
        for (int i = 0; i < 2; ++i) {
            const auto depth = std::abs(center[i])+marbleRadius-halfBoard[i];
            glm::vec2 n(0);
            n[i] = -glm::sign(center[i]);
            if (depth > 0) collide(n,depth);
        }
    }
    const auto travel = center-previous;
    const auto length = glm::length(travel);
    if (length > 1e-7f)
        rotation = glm::normalize(glm::angleAxis(length/marbleRadius,glm::vec3(travel.y,0,-travel.x)/length)*rotation);
    if (glm::distance(center,level.targets[reached].center) < targetRadius-.045f) ++reached;
}
} // namespace lightwell
