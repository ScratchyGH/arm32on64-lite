# Dynarmic patches

The runtime builds Dynarmic (azahar-emu/dynarmic at the commit `build.sh` names) with these changes, applied in
order of their names, each once. All are against Dynarmic's own sources and keep its license (BSD Zero Clause).

| Patch | What it changes | Why |
|:---:|:---|:---|
| `dynarmic-arm-decode-table.patch` | A32 decoder: the table that leads from an ARM instruction to its kind holds numbers | It held a copy of everything known of a kind at each of the places that lead to it: 0.7 MB, made when the first ARM instruction is translated |
| `dynarmic-arm64-ignore-standard-fpcr.patch` | arm64 back end: with `Unsafe_IgnoreStandardFPCRValue`, ASIMD float instructions run under the current FPCR instead of switching to the standard value around each one | Two FPCR writes per instruction made NEON float code about twelve times slower; denormals and NaN payloads can differ, and other results only in a program that sets another rounding mode than to nearest |
| `dynarmic-arm64-lockfree-exclusive.patch` | arm64 back end: with `Unsafe_IgnoreGlobalMonitor`, exclusive loads and stores become a compare-and-swap against the value read, without the process-wide monitor lock | A thread preempted while holding that lock stalled every other thread's atomics |
| `dynarmic-arm64-plain-halt-check.patch` | arm64 back end: the halt flag is read with a plain load at the links between blocks | A load-acquire there, in every round of every loop, held back the loads behind it, and orders nothing: the dispatcher, which a halt leads to, reads the flag again with acquire semantics |
| `dynarmic-arm64-prelude-cache.patch` | arm64 back end: a new translator makes the instruction cache forget only the part of its code cache that has code in it | It went through all of its 64 MB, line by line and with a page fault for each page, before a thread ran its first instruction; every block does its own part as it is emitted |
| `dynarmic-arm64-return-stack.patch` | arm64 back end: when the code cache is full and starts over, the return stack buffer is emptied | It kept the addresses of the blocks that were there, so a function waiting for a call to return was entered in the middle of other code |
| `dynarmic-arm64-table-dispatch.patch` | arm64 back end: branches through a register or memory, and returns that the return stack buffer does not know, find the next block in a table (`FastDispatch`, which only the x64 back end had) | Each of them left the translated code for a lookup in C++ |
| `dynarmic-asimd-missing.patch` | A32 decoder: ASIMD instructions it did not decode (VQRSHL, VADDHN, VSUBHN, VQDMLAL, VQDMULL and their scalar forms, among others) | Real apps' NEON code uses them; undecoded, they end the app |
| `dynarmic-block-ranges.patch` | Code invalidation: block ranges kept per page, and a block's range replaced when the block is translated again | Invalidating a range walked every block; stale entries made later invalidations miss blocks |
| `dynarmic-chained-handler-mask.patch` | The fault handler hands a fault that is not in translated code to the handler that was there before it with that handler's own signal mask, as the kernel would have called it | Android's crash reporter blocks every signal while it waits for the dump: called with none blocked, a signal for the thread (the runtime's own interrupt) cut its wait short, the process ended before the dump was taken, and no tombstone was written |
| `dynarmic-ignore-fpsr.patch` | A new `Unsafe_IgnoreFPSR` optimization: no reading of the host FPSR around every block | Reading it made float loops 2.7 times slower; apps do not read the cumulative flags (`accuracy=exact` turns it off) |
| `dynarmic-memory-abort.patch` | `check_halt_on_memory_access` on A32 leaves the registers as the instruction that aborts found them, with the elimination of register reads and writes still on: an instruction writes a base address back after its last access, a load whose result is unused stays, and a register write that a later one makes needless is done by the accesses that need it, only when they abort: those from which on something reads the register, and the one whose own instruction sets it next, as a handler may go on behind that. The arm64 back end reads the halt reason in its own width, and looks at it after exclusive accesses as well | Upstream turns that elimination off for it on x64 (+21 % instructions in the benchmark loops, against +0.5 % so), and on arm64 the registers were not in their place |
| `dynarmic-shared-blocks.patch` | arm64 back end: with `shared_blocks`, a block that two translators have made is kept, and the others copy it. Before that, everything the translation read, code and constants, is read again and has to be the same. Blocks with coprocessor instructions stay with their translator: addresses that belong to one thread are in them ([below](#blocks-that-threads-copy-from-one-another)) | Every new thread translated the C library, and the app's code it shares with other threads, for itself |
| `dynarmic-small-block-records.patch` | arm64 back end: what is kept of a translated block is two short lists, and nothing that is needed only while it is linked | Two hash tables for each block, a third one over them and a tree came to some 1.1 KB a block, for code of half a KB; now it is a quarter of a KB |
| `dynarmic-thumb-cmp-low-registers.patch` | A32 decoder: with `define_unpredictable_behaviour`, the 16-bit `CMP` meant for high registers runs as a compare when both registers are low | The manual leaves that form UNPREDICTABLE, ARM cores compare, and a Qt library has it: an app that reached it ended |
| `dynarmic-unlinked-halts.patch` | Branches through a register or memory (x64) and returns (both back ends) look at the halt flag before they go on to the next block | A loop made of such branches alone never saw a halt: its thread took no signal and kept running code that another thread had replaced |
| `dynarmic-vanished-file-pages.patch` | The fault handler takes SIGBUS on Linux as well, and an access through the page table can fault as one through fastmem can: it goes on in the callback | Linux raises SIGBUS for a mapped page that its file no longer has, whatever the table says of it; the process ended there, with the app's handler never called |
| `dynarmic-write-counts.patch` | With `Unsafe_IgnoreGlobalMonitor` on A32, exclusive stores to the same eight bytes count themselves (`ExclusiveMonitor::WriteCount`), and one fails when another was done since its load. Both back ends do exclusive accesses inline with fastmem; the arm64 one called the callbacks for each, and on x64 the load is no longer a locked instruction. On arm64 an addition or an exchange counts itself only where that matters ([below](#exclusive-stores-that-do-not-count-themselves)) | The compare-and-swap alone does not see a store that wrote the value that was there, and lock-free lists broke; with the monitor's lock an atomic operation takes many times as long |
| `dynarmic-written-blocks.patch` | arm64 back end: with `block_file` (`A32::BlockFile`), each block is given out as bytes, its code, its links and the reads of its translation with their answers, and a block of an earlier run is taken on the terms of `dynarmic-shared-blocks.patch`. The address of the counts of exclusive stores is a link, and a block that calls a function of the process by its address is marked (`own_addresses`) and not given out ([below](#blocks-kept-from-one-run-for-the-next)) | An app translated all of its code anew at every start, which was most of the time to its first frame |

## Exclusive stores that do not count themselves

`dynarmic-write-counts.patch` gives each address a count, which every exclusive store to it raises: a store fails when
another was done since its load, also one that put the old value back. But a count is memory that all threads write, and
with several threads on one address it costs as much as the value. So on arm64 a store leaves the count alone when its
load is right before it, with nothing but work on registers in between, as an addition or an exchange has it. Such a
pair needs no count for itself: it might as well have loaded the value in the moment in which it stores. Other pairs,
which may have read memory between their load and their store, still have to notice it. Take such a pair, with its load
L and its store S, and any number of short ones, P:

1. L marks the count, and P looks for the mark: where it is, P counts itself. Without this S misses every P.
2. L marks the count before it reads the value. Otherwise a P may look, find no mark, and store just after L has read.
3. P looks between the two halves of the host's own exclusive pair, whose second half fails when the value was written
   since the first. So of those that store after L has read, only the first can have looked too early: the next one's
   first half comes behind that store, and so behind the mark.
4. A P that stores the value that is there already always counts itself. So the one that looked too early changes the
   value, which S compares. For S to find the old value again a later P has to put it back, and that one counts itself.
5. A store that counts itself first takes the count: it changes it from what its load read to an odd number, or fails when
   it is another, and lets go of it after the store. S does so too. So between S's look at the count and its store there
   is no store that counts itself, and the one that may not have counted is seen by the value.

The mark stays, so that the word of a mutex is counted at every store, as before. An arm64 server with four cores, two
runs, ns for one addition by 1, 2 and 4 threads on one word:

| Counting | 1 thread | 2 threads | 4 threads |
|:---:|:---:|:---:|:---:|
| every store counted | 20, 20 | 326, 232 | 771, 763 |
| short pairs not counted | 14, 14 | 85, 60 | 249, 245 |
| no counts at all, which loses entries of lists | 15, 15 | 84, 95 | 293, 225 |

Where the mark is, an addition takes 1 ns longer than before (20 for 19), and a mutex the same time. Two more ideas were
measured and left out. Fetching the value for writing at the load of a short pair gained a fifth with four threads in one
run, and nothing in the other. Having the other loads wait for a store in the middle made compare-and-swap loops of four
threads 1.7 times as fast, but a spin lock or a mutex up to 1.4 times as slow in one of the two runs.

On x86-64 every store counts itself: there is no pair of instructions there whose second half fails after a write.

The phases `exchange` and `monitor` of `tests/atomics.c` test these stores.

## Blocks that threads copy from one another

With `dynarmic-shared-blocks.patch` no thread runs code in the cache of another. What is shared is a copy of a block's
bytes, which is data. A thread that takes a block copies the bytes into its own cache, links them there, and from then on
the block is like one it has translated. So this is what has to hold:

1. Publishing. A kept block is complete before it is entered under the lock of `SharedBlocks`, and nothing changes it
   after that. A thread finds it under the same lock, and so sees all of it.
2. Letting go. Any thread may take kept blocks out: the one of a location when it enters a newer one, and all when they
   come to 8 MB. A block's memory is freed when the last thread that is copying it is done (`shared_ptr`). Nobody is ever
   inside a kept block, so no running code is concerned.
3. The same code. A translation depends on the configuration, which all threads have the same, and on what it reads:
   instructions, whether memory is constant, constants. All of these questions are kept with their answers, and a thread
   takes the block only after it asked them again, in order, and got the same answers. If the code is replaced in that
   moment, the rule is the one for a translation of its own: this thread marks the page before it reads an instruction or
   a constant there, and who replaces code writes first and then looks at the marks. Either the new code is read, and the
   block is not taken, or the mark is seen, and this thread is told to drop what it has from there, the copy included
   (`AddRange`).
4. The same place. A block holds addresses that depend on where it is, or on whose it is, in its links only, and `Link`
   writes each of them anew, also the branches to blocks this thread does not have yet. Where a faulting access goes on is
   noted beside the code and is moved along. Coprocessor instructions are the exception, so blocks with them are not kept,
   and neither are those in which an access of this thread has left fastmem.
5. Changes to running code. As before, the code in a cache is written, linked anew and dropped only by the thread that
   runs it, in the dispatcher or in its fault handler. Other threads only leave it a note and set its halt flag.
6. The instruction cache. The thread that will run a copy writes it and then does for it what it does for every block:
   data cache cleaned and instruction cache invalidated by address, which reaches all cores, and an ISB for its own.
   When it moves to another core, the kernel's return to it does the same there as the ISB.

`tests/coherence.c`, `tests/threads.c` and the crowd of threads in `tests/faults.c` test this. Each of these mistakes
makes one of them fail: not asking again, not entering the copy's range, not moving the place after a fault, and keeping
blocks with coprocessor instructions.

## Blocks kept from one run for the next

`dynarmic-written-blocks.patch` gives a kept block out as bytes (`BlockFile::Keep`), and takes one of an earlier run
back (`BlockFile::Find`). The rules of the copies between threads hold, and these besides:

1. Nothing of the process in the code. A block reaches the dispatcher, other blocks and the page table through its links
   and the registers its prelude sets, and `Link` writes every link when the block is taken, to a block or to the
   dispatcher, so what the bytes held there is never run. The address of the counts of exclusive stores was a number in
   the code: it is a link now (`LinkTarget::WriteCounts`, four instructions). Coprocessors, host functions, the
   emitter's fallbacks for some vector float instructions and `very_verbose_debugging_output` call functions by their
   addresses: such a block is marked `own_addresses` and is not given out. The other threads of the process still copy
   it, as before; only blocks with coprocessor instructions stay with their translator.
2. Where a faulting access goes on is written as an offset in the block, and moved to where the block is taken.
3. Reading the bytes. `FromBytes` checks every count and offset against what it was given, and the block is taken only
   when every read of its translation, asked again, gets the same answer. The configuration is not in the bytes: the
   caller keeps blocks of one configuration apart from the others' (the runtime keys its file by them).
4. With `BlockFile::Check`, a block is translated anyway and compared with the one given, byte for byte: `Taken` when
   they are the same, `Mismatch` and the new one kept when not.
5. A block taken from the bytes is offered to the other threads as a block translated by this one is, once a second
   thread has asked for its location (`SharedBlocks::Keep`): they copy it from memory and do not read the bytes again.
   Its offsets are counted from the start of the code, which `TakeOver` handles for both kinds.
