// The option parser and the run of VeryFastTree for the shim, compiled with
// the C++ standard and the definitions of VeryFastTree (see
// tt_veryfasttree_run.hpp).
#include "tt_veryfasttree_run.hpp"

#include <CLI11.hpp>

#include <algorithm>
#include <iterator>
#include <stdexcept>

#include "src/Constants.h"
#include "src/Options.h"
#include "src/VeryFastTree.h"

// The parser of the VeryFastTree program (main.cpp), which patch 0001 keeps in
// the library.
void cli(CLI::App &app, std::string &name, std::string &version, std::string &flags, veryfasttree::Options &options,
         std::vector<std::string> &args);

namespace {

// Read the option tokens into options. The program leaves the GTR rates and
// frequencies and the disk computing flag of its options uninitialized; the
// shim starts from rates of 1, frequencies of 0.25 (the values of FastTree),
// and no disk computing. Return the message of the parser, or an empty text.
std::string parse(const std::vector<std::string> &tokens, veryfasttree::Options &options) {
    options = veryfasttree::Options{};
    std::fill(std::begin(options.gtrrates), std::end(options.gtrrates), 1.0);
    std::fill(std::begin(options.gtrfreq), std::end(options.gtrfreq), 0.25);
    options.diskComputing = false;

    CLI::App app;
    std::string name = veryfasttree::Constants::name;
    std::string version = veryfasttree::Constants::version;
    std::string flags = veryfasttree::Constants::compileFlags;
    std::vector<std::string> args = tokens;
    cli(app, name, version, flags, options, args);
    // The thread count comes from the request, never from OMP_NUM_THREADS.
    app.get_option("-threads")->envname("");
    // CLI11 reads the arguments from the end of the vector.
    std::vector<std::string> reversed(tokens.rbegin(), tokens.rend());
    try {
        app.parse(reversed);
    } catch (const CLI::ParseError &error) {
        std::string message = error.what();
        return message.empty() ? std::string("VeryFastTree rejects the options") : message;
    }
    return std::string();
}

}  // namespace

std::string tt_veryfasttree::check_options(const std::vector<std::string> &tokens) {
    veryfasttree::Options options;
    return parse(tokens, options);
}

void tt_veryfasttree::run(const std::vector<std::string> &tokens, int threads, std::istream &input,
                          std::ostream &output, std::ostream &log) {
    veryfasttree::Options options;
    const std::string message = parse(tokens, options);
    if (!message.empty()) {
        throw std::invalid_argument(message);
    }
    options.threads = threads;
    veryfasttree::VeryFastTree tree(options);
    tree.run(input, output, log);
}
