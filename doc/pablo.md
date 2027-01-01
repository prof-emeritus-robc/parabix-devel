# Pablo

Notes on Pablo, the language of bit stream programs: how its `While` loops carry bits from block to block, which loops are correct, and what could be added. The code is in `lib/pablo/compiler/carry_manager.cpp`, `compressed_carry_manager.cpp` and `pablo_compiler.cpp` (`compileWhile`).

A Pablo program describes operations on unbounded streams, but is run one block at a time (128 to 512 positions). An operation that moves bits to later positions (`Advance`, `ScanThru`, `MatchStar`, an addition) has a *carry-out*, the bits that leave the block, which is its *carry-in* in the next block. Outside of loops the compiler does this unseen. In a `While` loop an operation runs several times in each block, so its carries need a rule, and the rule limits the loops that can be written.

## 1. While loops in carry-collapsing mode

This is the default, and the mode of every loop in the code base but one (§2).

### 1.1 The rule for carries

In each block, for each operation of the loop:

- **The first iteration takes the carry-in** from the previous block. In later iterations the carry-in is 0.
- **The carry-outs of all iterations are ORed**, or *collapsed*, into one. The next block gets them together, in its first iteration.

The loop is entered if its condition has a 1 bit in the block, or if a carry into it is pending. It is then repeated while the condition has a 1 bit.

So the iterations of one block do not correspond to those of the next. A bit that leaves a block in the fifth iteration enters the next block in the first.

### 1.2 Loops must accumulate

This is correct when the loop follows bits that move independently of one another, and its result is the union of all the positions reached. The usual form has two Vars, as in the repetitions of regular expressions (`RE_Block_Compiler::processUnboundedRep`):

```
pending = start
accum = start
while pending:
    reached = Advance(pending, 1) & allowed
    pending = reached & ~accum
    accum = accum | reached
```

`pending` holds the positions reached for the first time in the last iteration, and `accum` all positions reached. A bit that crosses into the next block joins that block's first iteration, and it does not matter in which iteration it left.

The rules for writing a loop:

- **Only add bits to the results.** Each assignment to a result is of the form `v = v | new`. Never compute it afresh.
- **Advance either the new bits or the accumulated ones.** `accum = accum | (Advance(accum, 1) & allowed)`, repeated until nothing changes, is also correct.
- **Do not move the negation of something the loop computes.** `~accum` may be used in place, to drop positions already reached. But `Advance(~accum, 1)` treats positions not reached *yet* as not reached, and its carry-out cannot be taken back.
- **Make sure that it ends.** Each iteration must add something, or leave the condition empty. `& ~accum` does this.

### 1.3 What goes wrong otherwise

A loop that *recomputes* a value until it stops changing (a fixpoint) gives wrong results:

```
x = A
changed = 1
while changed:
    next = A | (B & Advance(x, 1))      # wrong: x is recomputed
    changed = next ^ x
    x = next
```

The second iteration has no carry-in. So a bit of `x` at the start of the block, which came from the previous block, is removed again. The next block also gets the OR of intermediate values, some of which may have been withdrawn. The results are right in the first block, so **test a loop on input of many blocks**, with runs that cross them.

Here the cure is to accumulate: `next = x | A | (B & Advance(x, 1))`.

**Where a value depends on the absence of another**, accumulating it alone is not enough. Use two Vars, for the positions *known to be in* and *known to be out*. Each only grows, and what depends on an absence reads the second. For `x = A ^ (B & Advance(x, 1))`:

```
in, out = 0, 0
changed = 1
while changed:
    p1 = B & Advance(in, 1)                     # B & Advance(x, 1) is known to be 1
    p0 = ~B | first | Advance(out, 1)           # ... known to be 0
    new_in  = (A & p0) | (~A & p1)
    new_out = (A & p1) | (~A & p0)
    changed = (new_in & ~in) | (new_out & ~out)
    in, out = in | new_in, out | new_out
```

`first` is the first position of the stream, where nothing comes before. xlit matches before contexts against converted text in this way ([xlit.md](xlit.md) §5.2).

### 1.4 How the carries are kept

- **Two slots for each carry**, used in alternate blocks (`selector`). A carry is read from the slot of this block and set to 0 there, and ORed into the slot of the next (`getNextCarryIn`, `setNextCarryOut`). This is what gives the later iterations a carry-in of 0.
- **Advances by 64 or more** keep their carries in a circular buffer, with an entry for this block and for each block that the advance can reach. A carry is ORed into the entry of the block in which it is due, and that block's first iteration reads the entry and sets it to 0 (`longAdvanceInLoop`). Outside of loops the buffer holds the last blocks of the operand instead, which allows only one execution in a block.
- **An `IndexedAdvance` by more than a block** keeps a queue of carries in index positions. Only its first execution in a block moves the queue on and takes the carry-in.
- **A summary** of the loop's carries says whether any is pending, and so whether a block may skip the loop.

An `If` inside a loop has an open bug with the default compressed carries: see [known-bugs.md](known-bugs.md).

### 1.5 Checking a loop

| Option | Use |
| --- | --- |
| `-CheckWhileProgress` | Fails if an iteration does not start from a later position than the one before. This is stricter than what §1.2 asks for |
| `-pablo-count-while-iterations=<regex>` | Counts the iterations of the loops in the kernels whose names match |
| `-CarryMode=BitBlock` | Keeps each carry in a whole block, rather than compressed. A difference in the output is a bug in the carry managers |

Nothing checks that a loop accumulates: see §3.2.

## 2. One carry state for each iteration

`loop->setRegular(false)` gives each iteration carries of its own, in an array that grows as needed. Iteration *t* continues iteration *t* of the previous block, and a block runs at least as many iterations as have carries pending.

This suits loops in which the number of the iteration has a meaning. The only one is `NestingDepth` (`lib/kernel/util/nesting.cpp`), where iteration *t* handles the brackets at depth *t*. It is no remedy for the loops of §1.3: the previous block may have stopped before iteration *t*, or not have reached its final value there.

## 3. Future work

### 3.1 A mode for fixpoints

A third mode would make the first loop of §1.3 correct as it is written (issue [#21](https://github.com/prof-emeritus-robc/parabix-devel/issues/21)):

- **Every iteration takes the same carry-in**, the final one of the previous block.
- **The next block gets the carry-out of the last iteration only.**

This is exact if values depend only on earlier positions. The previous block is then finished, and its final values are all that this block needs from it.

What it takes:

- **An enumeration** in place of the flag `isRegular`: collapsing, for each iteration, or fixpoint.
- **Carries:** read without clearing the slot, and overwrite instead of ORing. Advances by 64 or more could use the buffer of operand blocks that is used outside of loops, overwriting this block's entry, if it has room for this block as well.
- **An `If` skipped in a later iteration** must clear the carries that it wrote in an earlier one. This is the subtle part.
- **Entry:** the loop must run at least once in every block, as its carry slots would otherwise be out of date.
- **Restrictions at first:** no loops of the other modes inside, and no statements that count over blocks (`Count`, `EveryNth`).

The benefit is simpler programs: one Var in place of the pair *in* and *out*, and no such pair to get wrong. The number of iterations would be much the same, as it depends on how far bits travel within a block. No present loop needs the mode, since all have been written to accumulate. So it is worth adding when a kernel comes up for which the pair is costly or hard to find.

The loop must still reach a fixpoint. If values depend only on earlier positions it does, in at most one iteration for each position of the block, and one to see that nothing changes.

### 3.2 A check for loops that do not accumulate

A loop of the wrong form compiles without complaint, and fails only when a bit crosses a block. Two checks are possible:

- **When compiling:** `PabloVerifier` could follow each Var assigned in a loop, and report one that is moved (by an `Advance`, a scan or an addition) after a negation or an exclusive or. Some correct loops would be reported too, so it should be a warning, or have a way to mark a loop as checked.
- **When running:** an option like `-CheckWhileProgress` could check that no Var chosen by the author loses a bit from one iteration to the next. This is exact for the input at hand.

The check when running is the simpler one, and would have found the known cases.

### 3.3 Smaller extensions

- **The textual form of Pablo** has only the default mode. It would need a keyword for the others.
- **Bounded loops** (`ENABLE_BOUNDED_WHILE`) are in the source but not compiled. They would suit repetitions with a maximum, but the number of iterations already used is not known for bits that come from the previous block. So they fit the mode of §2, not the default.
