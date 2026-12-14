/*
 * The interface of the RAxML-NG archives of build_phylo: the functions of
 * tt_build.h for RAxML-NG 2.0.4, whose request, result, statuses, callbacks,
 * lifetimes, and call rules this header takes from tt_build.h.
 *
 * Variants: libtt_raxmlng.a (pkg-config module tt_raxmlng) runs with 1 thread
 * on every target; libtt_raxmlng_pthreads.a (tt_raxmlng_pthreads) runs with
 * the thread count of the request, from 1 to the hardware threads that
 * std::thread::hardware_concurrency() reports, with the threads of RAxML-NG
 * (std::thread), which every call starts and joins. Neither variant uses
 * OpenMP. RAxML-NG, coraxlib, and EBG are AGPL-3.0-or-later and CPythia is
 * GPL-3.0: a program that links either archive is distributed under the
 * AGPL-3.0 (share/doc/raxmlng/ holds the license texts).
 *
 * The request
 *   - Alignment: the encoding of tt_build.h, whose check rejects every byte
 *     other than a letter and - (so ? and . too) with TT_STATUS_INVALID_INPUT.
 *     The archive passes the sequences to RAxML-NG under the names @0, @1, ...
 *     and puts the names of the request at the leaves of the tree and in the
 *     log and messages; a model with @ returns TT_STATUS_INVALID_PARAMETERS.
 *     RAxML-NG reads the sequences as DNA (IUPAC codes in upper or lower case,
 *     O and X in upper or lower case as undetermined like N, and - as gap) and
 *     rejects any other letter (E, F, I, J, L, P, Q, Z), and fewer than 4
 *     sequences, with TT_STATUS_INVALID_INPUT and its own message, such as
 *     "Your alignment contains less than 4 sequences!"
 *   - Model: a model string of RAxML-NG for DNA, such as GTR+G4, HKY+I+G4,
 *     GTR{1/2/1/1/2/1}+FU{0.3/0.2/0.2/0.3}+G4m, or DNA for the model selection
 *     of RAxML-NG (--model DNA), which picks the best model by its criterion.
 *     The archive reads no file: a model string that names a file stays a
 *     model string, and the prefixes auto= and all= (partition files) return
 *     TT_STATUS_INVALID_PARAMETERS, as do AA, BIN, and auto, which select the
 *     models of other data types. RAxML-NG rejects other invalid models
 *     with TT_STATUS_INVALID_PARAMETERS and its own message
 *   - Seed: 0 to 2147483647 (2^31 - 1), passed as --seed; a larger seed returns
 *     TT_STATUS_INVALID_PARAMETERS
 *   - Options: tokens as on the command line of the raxml-ng program, each
 *     option and its value as separate tokens, each option at most once except
 *     --extra, applied in the order of the request (a later option overrides
 *     what an earlier one set). The archive adds --search --msa in-memory
 *     --data-type dna --nofiles --force perf_threads, --seed, and --threads,
 *     and accepts only these options, with the values in brackets; any other
 *     token returns TT_STATUS_INVALID_PARAMETERS. <count> is a whole number in
 *     decimal digits without sign or leading zero, <num> a finite decimal
 *     number without sign (10, 0.5, .5, 1e-6)
 *       --fast                  the fast tree search of RAxML-NG: 1 parsimony start tree (unless
 *                               --tree), simplified search, KH-mult stop rule, parsimony SPRs,
 *                               EM-Brent FreeRate optimization, no difficulty prediction
 *       --opt-topology <kw>     topology search [adaptive (default), adafast, simplified, classic,
 *                               nni, rbs, none]; adafast also sets --stop-rule kh-mult
 *       --nni-tolerance <num>   NNI tolerance of adafast and nni [above 0; default 1.0]
 *       --nni-epsilon <num>     NNI likelihood epsilon of adafast and nni [above 0; default 10]
 *       --stop-rule <kw>        stop rule of the search [off, kh, kh-mult, sn-rell, sn-normal]
 *       --tree <list>           start trees: auto, or rand{<count>} and pars{<count>} separated by a
 *                               comma, each at most once [counts 1 to 1073741823]
 *       --pythia-trees <count>  parsimony trees of the difficulty prediction [2 to 65535; default 24]
 *       --lh-epsilon <num>      likelihood epsilon of the search [above 0; default 10]; also turns
 *                               the stop rule off
 *       --lh-epsilon-triplet <num>  likelihood epsilon of the branch length triplets [0 or above;
 *                               default 1000]
 *       --spr-radius <count>    SPR radius [1 to 2147483647; default: detected]
 *       --spr-cutoff <num|off>  relative likelihood cutoff of the subtrees [above 0, or off;
 *                               default 1.0]
 *       --blmin <num>           minimum branch length [1e-300 or above; default 1e-6]; also sets
 *                               the decimals of the branch lengths of the tree
 *       --blmax <num>           maximum branch length [above 0; default 100]; --blmin, given or by
 *                               default, must be below --blmax, given or by default
 *       --blopt <kw>            branch length optimization [nr_fast, nr_safe, nr_oldfast,
 *                               nr_oldsafe, nr_fallback, nr_global]
 *       --opt-model <kw>        optimize the model parameters [on, off]
 *       --opt-branches <kw>     optimize the branch lengths [on, off]
 *       --opt-freerate <kw>     FreeRate optimization [auto, em-bfgs, em-brent, lbfgsb]
 *       --pat-comp <kw>         pattern compression [on, off]; the adaptive search and the
 *                               difficulty prediction need it
 *       --site-repeats <kw>     site repeats [on, off]
 *       --tip-inner <kw>        tip-inner kernels [on, off]
 *       --rate-scalers <kw>     per-rate scalers [on, off]; RAxML-NG turns them on above 2,000
 *                               sequences
 *       --outgroup <names>      names of the request separated by a comma, each at most once;
 *                               an unknown name returns TT_STATUS_INVALID_PARAMETERS
 *       --extra <kw>            one value per token, each group at most once:
 *                               pars-spr, pars-nospr (parsimony SPRs of the start trees);
 *                               brlen-start-pars, brlen-start-fixed (start branch lengths);
 *                               seq-allgap-keep, seq-allgap-remove, seq-allgap-error (sequences
 *                               without data; RAxML-NG fails on them by default);
 *                               seq-dup-keep, seq-dup-regraft, seq-dup-remove, seq-dup-error
 *                               (duplicate sequences; kept by default)
 *     RAxML-NG checks the combinations, such as --pat-comp off with the
 *     adaptive search, and returns TT_STATUS_INVALID_PARAMETERS with its own
 *     message
 *   - Thread count: 1 for libtt_raxmlng.a; 1 to the hardware threads for
 *     libtt_raxmlng_pthreads.a, passed as --threads. RAxML-NG splits the
 *     threads into workers that run start trees in parallel by the alignment
 *     and the start tree count only, never by the memory or load of the host
 *
 * The result
 *   - The best ML tree with the names of the request and branch lengths,
 *     without support values. With seq-allgap-remove or seq-dup-remove, the
 *     tree lacks the removed sequences; otherwise it has every sequence. The
 *     same request gives the same tree for the same thread count, target, CPU
 *     kernel (coraxlib selects SSE3, AVX, or AVX2 by the CPU on x86_64), and C
 *     library (RAxML-NG draws start tree seeds with rand())
 *   - The status of an error of RAxML-NG: TT_STATUS_INVALID_PARAMETERS while it
 *     reads the options and the model, TT_STATUS_INVALID_INPUT while it reads
 *     the alignment, TT_STATUS_INTERNAL during the search,
 *     TT_STATUS_OUT_OF_MEMORY for a failed allocation, also in a worker thread
 *   - The message: the ERROR lines of the RAxML-NG log without their prefix
 *     (at most 20), each on its own line, then the error that ended the call,
 *     such as "Your alignment contains less than 4 sequences!\nAlignment check
 *     failed (see details above)!"
 *   - The log: the log of RAxML-NG at TT_LOG_INFO, its lines that start with
 *     ERROR at TT_LOG_ERROR and with WARNING at TT_LOG_WARNING, without blank
 *     lines, with the names of the request; the message shows them too
 *
 * Progress and cancel
 *   - The progress grows through the difficulty prediction (to 0.10, per
 *     parsimony tree), the start trees (to 0.15, per tree), the model selection
 *     with --model DNA (to 0.30, per model evaluation), and the tree searches
 *     (to 1, per search, and within a search per search step and SPR round)
 *   - The archive asks is_cancelled on the thread of the call per start tree
 *     and tree search, per added sequence of each parsimony tree and per
 *     pruned subtree of its SPR rounds, per search step and SPR round, per
 *     model optimization round and parameter, per model evaluation, per
 *     optimized branch, per node of an NNI round, and per pruned subtree of an
 *     SPR round. The other threads of the call stop at their next such point,
 *     and the call returns after it joined them
 *   - The time from a cancel to the return of the call is the work of each
 *     thread up to its next such point, such as one optimization of a model
 *     parameter over the whole alignment, which grows with the sequence count
 *     and the alignment length; it has no measured bound
 *   - The points are coarser than the tt_build.h rule of one question per
 *     node of each tree traversal: the likelihood traversals inside one
 *     optimization of a model parameter ask no question
 */
#ifndef TT_RAXMLNG_H
#define TT_RAXMLNG_H

#include "tt_build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build a tree with RAxML-NG; see tt_build.h. */
tt_status tt_raxmlng_build(const tt_build_request *request, tt_build_result *result);

/* Free the buffers of a result of tt_raxmlng_build(); see tt_build.h. */
void tt_raxmlng_free_result(tt_build_result *result);

#ifdef __cplusplus
}
#endif

#endif /* TT_RAXMLNG_H */
