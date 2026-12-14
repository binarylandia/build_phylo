/*
 * The interface of the RAxML 8 archives of build_phylo: the functions of
 * tt_build.h for RAxML 8.2.13 (commit 36ec361 of standard-RAxML), whose
 * request, result, statuses, callbacks, lifetimes, and call rules this header
 * takes from tt_build.h.
 *
 * Variants: libtt_raxml8.a (pkg-config module tt_raxml8) runs with 1 thread
 * on every target; libtt_raxml8_pthreads.a (tt_raxml8_pthreads) runs with the
 * thread count of the request, from 1 to the hardware threads that
 * std::thread::hardware_concurrency() reports, in the calling thread and
 * worker threads of RAxML that every call starts and joins (the Pthreads
 * version of RAxML). Neither variant uses OpenMP. RAxML is GPL-2.0-or-later
 * and its sse2neon.h (aarch64) MIT: share/doc/raxml8/ holds the license texts.
 *
 * The request
 *   - Alignment: the encoding of tt_build.h, with names of at most 255 bytes;
 *     a longer name returns TT_STATUS_INVALID_INPUT. The archive passes the
 *     names to RAxML unchanged, and the tree carries them. The archive
 *     rejects a character other than a letter or -, such as ?, with
 *     TT_STATUS_INVALID_INPUT. RAxML reads the sequences as DNA (IUPAC codes
 *     in upper or lower case, U as T, - N O X as undetermined) and rejects
 *     any other letter, and fewer than 4 sequences, with
 *     TT_STATUS_INVALID_INPUT and its own message, such as "TOO FEW SPECIES
 *     (RAxML 8 needs at least 4 sequences)"
 *   - Model: a DNA model of RAxML 8, passed as -m: GTRCAT or GTRGAMMA, with
 *     I (proportion of invariable sites) and then X (ML base frequencies)
 *     appended, or ASC_GTRCAT, ASC_GTRGAMMA with an optional X (ascertainment
 *     bias correction, which needs --asc-corr and an alignment without
 *     invariable sites); any other model returns TT_STATUS_INVALID_PARAMETERS
 *   - Seed: 1 to 9223372036854775807 (2^63 - 1), passed as -p; another seed
 *     returns TT_STATUS_INVALID_PARAMETERS. RAxML uses the lowest 32 bits
 *   - Options: tokens as on the command line of the raxmlHPC program, each
 *     option and its value as separate tokens, each option at most once. The
 *     archive adds -s, -n, -m, -p, and for libtt_raxml8_pthreads.a -T, and
 *     accepts only these options, with the values in brackets; any other
 *     token returns TT_STATUS_INVALID_PARAMETERS. <count> is a whole number in
 *     decimal digits without sign or leading zero, <num> a finite decimal
 *     number without sign (10, 0.5, .5, 1e-6)
 *       -f <kw>          algorithm [d: rapid hill climbing (default), o: hill climbing without
 *                        the cutoff of -f d, t: -f d with the subtrees in random order, T:
 *                        thorough SPR optimization of one starting tree, E: fast search
 *                        (experimental), F: fast search with more SPRs (experimental)]; E and
 *                        F return a tree without branch lengths
 *       -y               only the randomized stepwise addition parsimony tree, with its
 *                        parsimony SPRs, without branch lengths
 *       -X               only the stepwise addition parsimony tree, without branch lengths
 *       -d               random starting trees in place of parsimony trees
 *       -N <count>       searches from different starting trees; the best tree is the result
 *                        [1 to 1000; default 1]; -f d, o, t only: -y, -X, -f T, E, and F
 *                        use one starting tree and ignore -N
 *       -c <count>       rate categories of CAT [1 to 1000; default 25]
 *       -e <num>         likelihood epsilon of the model optimization [1e-6 or above; default
 *                        0.1]; RAxML lowers it to 0.001 for models with I; -f E and F
 *                        optimize the model with the epsilon 10 and ignore -e
 *       -i <count>       initial rearrangement radius of the SPR search of -f d, o, t, which
 *                        RAxML else determines [1 to 2147483647]; -f T searches with the
 *                        radii 1 to 10 and -f E, F with the radius 20, and both ignore -i
 *       -F               search under CAT and stop: no final GAMMA optimization; the result is
 *                        the tree of the run with the best CAT likelihood, without branch
 *                        lengths
 *       -V               CAT without rate heterogeneity (only with GTRCAT models)
 *       -u               median for the discrete GAMMA rates, in place of the mean
 *       -D               stop the search of -f d, o, t when the RF distance of two SPR cycles
 *                        is below 1 %
 *       -H               no pattern compression
 *       -U               memory saving for gappy alignments; not with GTRGAMMAI, and not on
 *                        WebAssembly, whose generic kernels lack it: RAxML returns
 *                        TT_STATUS_INVALID_PARAMETERS
 *       -O               keep sequences that consist entirely of undetermined values, which
 *                        RAxML else rejects with TT_STATUS_INVALID_INPUT; -f E and F skip
 *                        this check of the sequences and keep them without -O
 *       -o <names>       outgroup: names of the request separated by a comma, each at most
 *                        once; an unknown name returns TT_STATUS_INVALID_PARAMETERS
 *       --no-bfgs        Brent in place of BFGS for the GTR rates
 *       --JC69, --K80, --HKY85  the substitution model in place of GTR, at most one
 *       --asc-corr <kw>  ascertainment bias correction of ASC_ models [lewis]
 *     RAxML checks the combinations, such as -V with GTRGAMMA, and returns
 *     TT_STATUS_INVALID_PARAMETERS with its own message
 *   - Thread count: 1 for libtt_raxml8.a; 1 to the hardware threads for
 *     libtt_raxml8_pthreads.a, passed as -T. With 1 thread, both archives give
 *     the same tree
 *
 * The result
 *   - The tree that the raxmlHPC program writes as its result: RAxML_bestTree
 *     (-f d, o, t, T), RAxML_fastTree (-f E, F), the starting tree (-y, -X),
 *     or the best run's RAxML_result (-F), unrooted, with the names of the
 *     request. The same request gives the same tree for the same thread
 *     count, target, and CPU kernel (SSE3 on x86_64, SSE3 through sse2neon.h
 *     on aarch64, generic C on WebAssembly)
 *   - The status of an error of RAxML: TT_STATUS_INVALID_PARAMETERS while it
 *     checks the options and the model, TT_STATUS_INVALID_INPUT while it reads
 *     and checks the alignment, TT_STATUS_INTERNAL during the search,
 *     TT_STATUS_OUT_OF_MEMORY for a failed allocation, also in a worker thread
 *   - The message: the error report of RAxML, its lines from the first line
 *     that starts with ERROR or Error (else from the start of the step that
 *     failed), at most 20, joined by line ends
 *   - The log: what RAxML writes to stdout and stderr, at TT_LOG_INFO, lines
 *     that start with ERROR or Error at TT_LOG_ERROR, with WARNING, Warning,
 *     or IMPORTANT WARNING at TT_LOG_WARNING, without blank lines. It names
 *     the files of the program, which the archive does not write
 *
 * Progress and cancel
 *   - The progress grows through the setup (to 0.02), the searches of -N (to
 *     0.85, or 0.99 with -F; per search a tenth for its starting tree by
 *     added sequences, then per SPR cycle), the final GAMMA model optimization
 *     (to 0.9), and the final thorough optimization (to 0.99, per pruned
 *     subtree)
 *   - The archive asks is_cancelled on the thread of the call before the
 *     search, per added sequence of each starting tree, per node of its
 *     parsimony SPRs, per pruned subtree of each SPR round, and per likelihood
 *     evaluation and branch length optimization. A worker thread that runs a
 *     job finishes it first; the call returns after it joined the workers
 *
 * Process state
 *   - RAxML parses its options with getopt_long(). A call leaves optind,
 *     opterr, optopt, and optarg as the caller set them, after every status.
 *     The libc keeps more state of a parse (glibc: the ordering of the
 *     options), which a caller resets for a new parse with optind = 0
 *   - A call saves the floating-point environment of the calling thread,
 *     installs the default environment (FE_DFL_ENV: round to nearest, all
 *     exceptions masked, no flush to zero) before parsing options (including
 *     -e) and running RAxML, and restores the saved environment on every exit
 *     without raising exceptions (x87 and MXCSR on x86_64; FPCR and FPSR on
 *     aarch64; no-op on WebAssembly). Both control modes and pre-call
 *     exception flags are restored. During the run, RAxML's _mm_setcsr()
 *     enables flush to zero on x86_64; on aarch64, sse2neon.h sets only the
 *     rounding mode and does not enable flush to zero
 */
#ifndef TT_RAXML8_H
#define TT_RAXML8_H

#include "tt_build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build a tree with RAxML 8; see tt_build.h. */
tt_status tt_raxml8_build(const tt_build_request *request, tt_build_result *result);

/* Free the buffers of a result of tt_raxml8_build(); see tt_build.h. */
void tt_raxml8_free_result(tt_build_result *result);

#ifdef __cplusplus
}
#endif

#endif /* TT_RAXML8_H */
