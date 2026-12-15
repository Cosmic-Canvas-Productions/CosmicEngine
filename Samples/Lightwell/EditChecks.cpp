#include "Editing.hpp"
#include "Gallery.hpp"
#include <Core/Paths.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace lightwell {
namespace {
namespace fs = std::filesystem;
using namespace cosmic;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void reject(auto operation, const char* message) {
    try { operation(); }
    catch (const std::runtime_error&) { return; }
    throw std::runtime_error(message);
}

struct Scratch {
    fs::path root;
    Scratch() {
        root = fs::temp_directory_path()/("Lightwell-edit-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        require(fs::create_directory(root),"Cannot reserve a fresh test directory");
    }
    ~Scratch() {
        std::error_code ec;
        for (auto file : {"Board-edit-1.level","Board-edit-2.level","bad.level","frame.png"})
            fs::remove(root/file,ec);
        fs::remove(root,ec);
    }
    std::vector<char> image() const {
        std::ifstream input(root/"frame.png",std::ios::binary);
        std::vector<char> bytes(std::istreambuf_iterator<char>{input},{});
        require(bytes.size() > 200,"Missing edited frame");
        return bytes;
    }
};

bool same(const Level& a, const Level& b) {
    return a.nextId == b.nextId && a.start == b.start && a.targets == b.targets && a.posts == b.posts &&
        std::ranges::equal(a.cameras,b.cameras,[](const auto& x, const auto& y) {
            return x.eye == y.eye && x.target == y.target && x.up == y.up &&
                   x.verticalFovRadians == y.verticalFovRadians;
        });
}

void history(Level board, const Scratch& scratch) {
    const auto ring = board.targets.front().id, post = board.posts.front().id;
    const auto original = board;
    size_t camera = 1;
    Board play(board);
    BoardEditor tools;
    tools.toggle(board,play,camera);
    tools.pick(board,ring,{});
    reject([&]{ tools.move(board,board.start); },"Accepted overlapping start");
    reject([&]{ tools.move(board,glm::vec2(.1f,9.f)); },"Accepted position beyond the board");
    require(same(board,original) && !tools.modified(),"Failed move changed the level");
    tools.reorder(board,1);
    require(board.targets[1].id == ring,"Reordering broke the ring identity");
    tools.remove(board);
    require(!board.position(ring),"Deleted target is present");
    tools.undo(board);
    tools.undo(board);
    require(same(board,original) && tools.highlight() == ring && !tools.modified(),"Undo lost a ring");
    tools.redo(board);
    require(board.targets[1].id == ring && tools.modified(),"Redo lost the target order");
    tools.undo(board);
    tools.pick(board,post,{});
    tools.resize(board,.02f);
    require(board.posts.front().radius > original.posts.front().radius,"Post edit missing");
    tools.undo(board);
    tools.tool(BoardEditor::Tool::Ring);
    tools.pick(board,{},glm::vec2(0,0));
    const auto id = board.targets.back().id;
    tools.undo(board);
    tools.tool(BoardEditor::Tool::Post);
    tools.pick(board,{},glm::vec2(0,0));
    tools.redo(board);
    require(!board.position(id) && board.posts.back().id > id,"A branch reused an undone object ID");
    auto name = tools.saveCopy(board,scratch.root/"Board.level");
    require(same(board,Level::load(name)) && !tools.modified(),"Versioned level round trip changed the board");
    reject([&]{ original.saveNew(name); },"Saved over a previous board");
    require(same(board,Level::load(name)),"A refused save changed the original file");
    auto damaged = board;
    damaged.posts.front().id = ring;
    reject([&]{ damaged.validate(); },"Accepted a duplicate ID");
    auto bad = scratch.root/"bad.level";
    for (auto line : {"lightwell 5 4\n", "lightwell 2 0\n", "lightwell 2 -1\n",
                      "lightwell 2 1\n","lightwell 2 5\npost 1 1 0 .1\n","lightwell 2 5\ntarget -3 1 0\n"}) {
        std::ofstream out(bad);
        out << line << "start -1 0\ntarget 1 0 0\ncamera 0 5 5 0 0 0 43\n";
        out.close();
        require(bool(out),"Cannot prepare damaged board");
        reject([&]{ (void)Level::load(bad); },"Accepted a damaged level");
    }
}
} // namespace

void checkEditing(const std::filesystem::path& path, RendererOptions options, unsigned cycles) {
    Scratch files;
    auto level = Level::load(path);
    require(level.targets.size() >= 2 && !level.posts.empty() && level.cameras.size() >= 3,
            "The editing test uses the supplied Gallery.level");
    history(level,files);
    const auto model = createModel();
    auto geometry = model.geometry();
    geometry.localLights = LocalLights::Meshes;
    options.viewportCapacity = 1;
    Renderer renderer(OffscreenTarget{480,270},geometry,standard::shaders(geometry),options);
    require(renderer.info().pickingAvailable,"Lightwell needs GPU picking");
    const auto edit = renderer.createViewport(336,224);
    const auto top = level.cameras.size()-1;
    const CameraFrame overhead(level.cameras[top],1.5f);
    BoardEditor tools;
    Board board(level);
    size_t camera = 0;
    tools.toggle(level,board,camera);
    auto gallery = std::make_unique<Gallery>(model,level);
    auto update = [&] { gallery->update(level,board,tools.highlight()); };
    auto submit = [&](bool cut, std::optional<PickRequest> pick = {}, const char* capture = nullptr) {
        auto view = gallery->camera(level,camera,0,cut);
        view.resetTransport = cut;
        auto side = view;
        side.setCamera(level.cameras[top]);
        side.pick = pick;
        const std::array<CameraRender,2> group{{{edit,side},{{},view,capture}}};
        require(renderer.renderViews(gallery->scene(),group),"Could not render the board cameras");
    };
    uint64_t serial = 0;
    auto click = [&](glm::vec3 world) {
        const auto point = overhead.project(world);
        require(bool(point),"Edit target outside overhead camera");
        submit(true,PickRequest{point->uv,++serial});
    };
    auto read = [&] {
        renderer.waitIdle();
        auto result = renderer.pollPick();
        require(result && result->id == serial && result->viewport == edit && result->hit,"Missing edit pick");
        return *result;
    };
    auto beacon = [&] { return glm::vec3(gallery->scene().instance(gallery->beacon()).world[3]); };
    auto capture = [&] {
        auto name = cosmic::pathToUtf8(files.root/"frame.png");
        submit(true);
        submit(false);
        submit(false,{},name.c_str());
        return files.image();
    };

    // Pick a real ring and a position on the felt from the second camera.
    const auto id = level.targets.front().id;
    click(beacon());
    tools.pick(level,gallery->pickedObject(read()),{});
    require(tools.highlight() == id,"Wrong ring selected");
    update();
    auto handle = gallery->scene().find({id,0}).value();
    click({0,surfaceY,0});
    const auto location = gallery->pickedPosition(read());
    require(location && glm::length(*location) < .04f,"Missing or inaccurate board hit");
    tools.pick(level,{},location);
    update();
    require(level.position(id) == location && gallery->scene().find({id,0}) == handle,
            "Moving a target lost its renderer instance");
    const auto saved = tools.saveCopy(level,files.root/"Board.level");
    const auto expected = level;
    require(saved.filename() == "Board-edit-2.level","Numbered save collided with another level");

    click(beacon());
    level = Level::load(saved);
    require(same(expected,level),"A saved target moved during reload");
    gallery = std::make_unique<Gallery>(model,level);
    update();
    require(!gallery->pickedObject(read()),"A delayed click selected the new copy of the scene");

    // Delete and undo before consuming the GPU result. The application
    // restores its ID. The renderer must retire the original generation.
    click(beacon());
    auto old = gallery->beacon();
    tools.remove(level);
    update();
    require(!gallery->scene().contains(old) && !gallery->scene().find({id,0}),"Deleted object still alive");
    tools.undo(level);
    update();
    auto stale = read();
    require(stale.hit->instance == old && !gallery->pickedObject(stale) && tools.highlight() == id &&
            gallery->beacon() != old && same(expected,level),"A stale click survived delete and undo");
    click(beacon());
    require(gallery->pickedObject(read()) == id,"Restored target cannot be selected");

    const auto reference = capture();
    uint64_t bytes = 0;
    for (unsigned round = 0; round < cycles; ++round) {
        tools.toggle(level,board,camera);
        require(tools.preview() && !tools.highlight(),"Selection leaked into play");
        camera = 1;
        board.center = level.targets[0].center;
        board.tick(level,{});
        update();
        submit(true);
        for (int step = 0; step < 16; ++step) board.tick(level,{.75f,.5f});
        require(board.reached == 1 && board.center != level.start,"Preview simulation did not move");
        update();
        submit(false);
        tools.toggle(level,board,camera);
        update();
        require(tools.active() && camera == 0 && tools.highlight() == id && board.reached == 0 &&
                board.center == expected.start && same(expected,level),"Play mutated edit state");
        require(capture() == reference,"Restored board image changed");
        renderer.waitIdle();
        auto current = renderer.memoryStats().allocatedBytes();
        if (!round) bytes = current;
        require(current == bytes,"Edit preview allocations grew");
    }
    std::cout << "Edit preview verified " << cycles << " cycles, " << serial
              << " picks, " << bytes << " active bytes, all restored images matched\n";
}
} // namespace lightwell
