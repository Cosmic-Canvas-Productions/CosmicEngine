#include <Scene/Document.hpp>
#include <Core/WorkBatch.hpp>
#include <flecs.h>

#include "Scenario.hpp"
#include "Storage.hpp"
#include "Checkpoint.hpp"
#include "Runner.hpp"

int main(int argc, char** argv) {
    return study::run(argc,argv);
}
