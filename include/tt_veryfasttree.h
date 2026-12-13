/*
 * The interface of the VeryFastTree archives of build_phylo: the functions of
 * tt_build.h for VeryFastTree 4.0.5, whose request, result, statuses,
 * callbacks, lifetimes, and call rules this header takes from tt_build.h.
 *
 * Variants: libtt_veryfasttree.a (pkg-config module tt_veryfasttree) runs with
 * 1 thread on every target; libtt_veryfasttree_omp.a (tt_veryfasttree_omp)
 * runs with the thread count of the request, from 1 to the CPU cores that the
 * OpenMP runtime detects, and restores the OpenMP thread count and nesting of
 * the calling thread on return.
 *
 * The request
 *   - Alignment: at least 3 sequences, the encoding of tt_build.h. The archive
 *     reads the letters in upper case and returns TT_STATUS_INVALID_INPUT for a
 *     letter that is no IUPAC nucleotide code (ACGTURYSWKMBDHVN); VeryFastTree
 *     itself reads such a letter as a gap. VeryFastTree reads each code other
 *     than A, C, G, T (U as T) as unknown
 *   - Model: empty. The options select the model: Jukes-Cantor without -gtr,
 *     20 CAT rate categories without -cat or -nocat
 *   - Seed: not used. VeryFastTree draws random numbers only for support
 *     values, which the archive leaves out (-nosupport), and its -seed option
 *     has no effect in 4.0.5
 *   - Options: tokens as on the command line of the VeryFastTree program, each
 *     option at most once, in any order. -nt and -nosupport are required.
 *     The archive checks the form of each value below and the range in
 *     brackets of each <int>, then reads the tokens with the parser of the
 *     program (cli() of main.cpp, CLI11 1.7.1), which checks the other ranges
 *     in brackets; every other token returns
 *     TT_STATUS_INVALID_PARAMETERS with the message of the archive or of the
 *     parser. <int> is a whole number in decimal digits with an optional
 *     leading minus and without leading zero, within the int range; <num> a
 *     finite decimal number: an optional leading minus, digits with an
 *     optional decimal point, and an optional exponent (e or E, an optional
 *     sign, digits), such as 0.25, -.5, or 1e-5
 *       -nt                    nucleotide alignment (required)
 *       -nosupport             no support values (required)
 *       -gtr                   GTR model in place of Jukes-Cantor
 *       -gtrrates <num> x 6    fixed GTR rates ac ag at cg ct gt [each >= 1e-5]; implies -gtr
 *       -gtrfreq <num> x 4     fixed frequencies A C G T [each >= 1e-5]; implies -gtr. The parser
 *                              sums the first 4 GTR rates in place of the frequencies and fails
 *                              unless that sum is within 0.01 of 1 (rates start at 1, so -gtrfreq
 *                              works only with -gtrrates), then divides the frequencies by it
 *       -cat <int>             rate categories [1 to 1000]
 *       -nocat                 1 rate category; wins over -cat
 *       -gamma                 report the discrete gamma likelihood and rescale the lengths
 *       -double-precision      double precision; ML optimization uses a 5e-9 minimum branch
 *                              length in place of 5e-4 (-noml keeps minimum-evolution lengths,
 *                              and -gamma can rescale the final lengths)
 *       -slow                  exhaustive neighbor joining [not with -fastest]
 *       -fastest               visible-set search, -refresh 0.5 [not with -slow]
 *       -notop                 no top-hits heuristic
 *       -topm <num>            top-hit list size factor [any; <= 0 turns the heuristic off, as does a
 *                              list size below 4 or of half the sequences or more]
 *       -close <num>           always rejected: the parser checks the value before it reads it
 *       -refresh <num>         [any value, unless the top-hits heuristic is off: the parser
 *                              checks the value before it reads it]
 *       -2nd, -no2nd           2nd-level top hits on or off; ignored with more than 1 thread
 *       -nj, -bionj            unweighted or weighted joins
 *       -rawdist               uncorrected distances
 *       -pseudo <num>          pseudocount weight [>= 0]
 *       -nome                  no minimum-evolution NNIs and SPRs
 *       -nni <int>             ME NNI rounds [any; -1 = 4*log2(N), other values < 1 = none]
 *       -spr <int>             ME SPR rounds [any; < 1 = none]
 *       -sprlength <int>       longest SPR move [up to 1000; < 1 = no SPR moves]
 *       -slownni               no skipping of unchanged subtrees in NNIs
 *       -noml                  no maximum likelihood
 *       -mllen                 ML branch lengths without ML NNIs
 *       -mlnni <int>           ML NNI rounds [any; -1 = 2*log2(N), other values < 1 = none]
 *       -mlacc <int>           optimization rounds per NNI [>= 1]
 *       -threads-mode <int>    1 deterministic, 0 faster and may change the tree [0 or 1]
 *       -threads-level <int>   degree of parallelization [0 to 4]; 4 runs SPR like 3
 *       -threads-ptw <int>     partitioning tendency window [>= 10]
 *       -fastexp <int>         0 libm double, 1 libm single, 2 fast double, 3 fast single [0 to 3]
 *     Of two flags that set the same setting, the one that the parser defines
 *     later wins, whatever their order in the request
 *   - Thread count: 1 for the single-threaded archive; 1 to the CPU cores of
 *     the OpenMP runtime for the OpenMP archive. The environment variable
 *     OMP_NUM_THREADS has no effect
 *
 * The result
 *   - The tree with the names of the request, without support values. The same
 *     request gives the same tree with 1 thread, and with more threads in the
 *     deterministic mode (-threads-mode 1, the default) for the same thread
 *     count, target, and CPU; -threads-mode 0 can give another tree on each call.
 *     With 1 thread the tree is that of the VeryFastTree program; with more
 *     threads, sums that the archive adds in thread order can differ from the
 *     program in the last bits, which can change the tree in rare cases
 *   - The status of an error of VeryFastTree: TT_STATUS_INVALID_PARAMETERS while
 *     it reads the options, TT_STATUS_INVALID_INPUT while it reads the
 *     alignment, TT_STATUS_INTERNAL while it builds the tree,
 *     TT_STATUS_OUT_OF_MEMORY for a failed allocation, also inside an OpenMP
 *     parallel region
 *   - The log: the log lines of VeryFastTree at TT_LOG_INFO, among them the
 *     line "VeryFastTree Version 4.0.5 ... Double precision" with
 *     -double-precision and without it otherwise
 *
 * Progress and cancel
 *   - The progress grows per neighbor join (up to 0.1), per ME NNI and SPR round
 *     (up to 0.3), per ML lengths and ML NNI round and optimization of all
 *     lengths (up to 0.95), with the split tests (up to 0.99), and reaches 1
 *     with the tree
 *   - The archive asks is_cancelled per join, per seed and node of the top
 *     hits, and per node of each NNI, SPR, branch length, likelihood, and split
 *     test traversal. A cancel inside an OpenMP parallel region stops the
 *     other threads at their next node, and the call returns after the region
 *   - Bounds, measured on the 2000 sequences of TreeTime's data/rsv/a/2000
 *     (x86_64 Linux, default options, a shared host at load average 50 to 80
 *     on 20 threads): the call returned 0.004 to 0.135 s after is_cancelled
 *     answered nonzero. Only the thread of the call asks is_cancelled, so the
 *     longest time between two questions bounds the cancel latency: 1.2 to
 *     2.3 s with 1 thread (during the joins), and 3.6 to 5.7 s with 4 threads,
 *     where the thread of the call waits at the end of a parallel ML NNI pass
 *     for the other threads to finish their subtrees. Both grow with the
 *     alignment and the host load
 */
#ifndef TT_VERYFASTTREE_H
#define TT_VERYFASTTREE_H

#include "tt_build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build a tree with VeryFastTree; see tt_build.h. */
tt_status tt_veryfasttree_build(const tt_build_request *request, tt_build_result *result);

/* Free the buffers of a result of tt_veryfasttree_build(); see tt_build.h. */
void tt_veryfasttree_free_result(tt_build_result *result);

#ifdef __cplusplus
}
#endif

#endif /* TT_VERYFASTTREE_H */
