// The part of the VeryFastTree shim that compiles with the C++ standard of
// VeryFastTree (C++11), as one translation unit with the parser of its program
// (cli() of main.cpp): tt_veryfasttree.cpp includes only this header, so no
// class of CLI11 or VeryFastTree has two definitions of different C++
// standards in the archive.
#pragma once

#include <iosfwd>
#include <string>
#include <vector>

namespace tt_veryfasttree {

// Read option tokens with the parser of the VeryFastTree program, as its
// command line without the program name, and without the environment
// variable OMP_NUM_THREADS. Return the message of the parser, or an empty
// text when it accepts the tokens.
std::string check_options(const std::vector<std::string>& tokens);

// Read the option tokens as check_options() does, and build the tree of the
// alignment in input (FASTA) with the given thread count: write the tree to
// output and the log of VeryFastTree to log.
void run(const std::vector<std::string>& tokens, int threads, std::istream& input, std::ostream& output,
         std::ostream& log);

}  // namespace tt_veryfasttree
