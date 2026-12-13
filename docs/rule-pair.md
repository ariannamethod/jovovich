# Two rules, one file

A reviewer waits for EOF. Its benchmark expects six answers. Who closes the
input? In [#96](https://github.com/ariannamethod/jovovich/pull/96) the first
condition lives in the README and the second in the benchmark documentation.
JOVOVICH can read both passages before casting one vote on the driver.

## Try it on #96

Use a full checkout with the pinned submodules. Put the original
[`jovovich.gguf` and `tokenizer.gguf`](https://huggingface.co/ataeff/jovovich/tree/0eac460171f26a9582d2d25dc86a96350c2a4dca)
in `~/Downloads` or set `JOVOVICH_WEIGHTS` to their directory. The opt-in
test needs Git with `--attr-source`, a C compiler, Make and Python 3.
On a clean Apple Silicon build this target selects Accelerate.

```sh
make -j2 check-pair96
```

The test prints a fresh directory under `build/`. It writes the question
order, file, expected directions, probe digest and model manifest to
`protocol.json` before starting inference. Each response goes into
`answers.jsonl` as it arrives. Read `results.json` alongside `batch.jsonl`.
For one model process per question after building, run
`python3 tests/check_rule_pair_96.py --each`. To run Git, AML and the real
benchmark drivers without the weights, use `--prepare-only`.

The trial compares these inputs in both directions. R and D refer to
verbatim lines in each direction's **base** commit.

| Order | Question |
|---|---|
| R | README.md 97–101. When does the reviewer read through EOF? |
| D | docs/review-latency.md 43–47 on the repair, 43–46 on the reversal. What makes a timing record valid? |
| RD | README followed by benchmark documentation |
| DR | Benchmark documentation followed by README |

Each direction gets a fresh journal. Save each rule, recall it in a new
process and compare the packed bytes. The probe compiles
`tools/bench_review.c` at `5f8ed1b` and `31bd40e` for each rule. A test
double consumes input through EOF before sending the recorded answers.
The old driver sends one row and waits for a reply. A four-second timeout
counts as that regression only after the double received exactly one row
and emitted zero answers. The repair supplies six rows and exits cleanly
after receiving all six answers. The original OneJev checkpoint judges the
driver patch with this measured evidence. The expected file decisions are
CLEAN on the repair and CONCERN on its deliberate reversal.

## Use a different file

From the JOVOVICH root, select two Git passages for the same change.
The following example uses only the two literal quotations.

```sh
set -e
base=5f8ed1b4691207bc1a78cc28d548eb5915b4554e
head=31bd40e43ebc0ad1481b5082e00d11a6fce2c985
driver=tools/bench_review.c
work=$(mktemp -d)
./build/jovovich-pack . "$base" "$head" README.md "$driver" 97 101 > "$work/r"
./build/jovovich-pack . "$base" "$head" docs/review-latency.md "$driver" 43 47 > "$work/d"
cat "$work/r" "$work/d" | ./build/jovovich-replay pair . > "$work/rd.jsonl"
weights=${JOVOVICH_WEIGHTS:-"$HOME/Downloads"}
./build/jovovich "$weights/jovovich.gguf" "$weights/tokenizer.gguf" --json < "$work/rd.jsonl"
```

For remembered rules, pack each row with its own key and pass
`pair REPO --memory DIR` to check both historical receipts. To add an
execution observation, first use `jovovich-replay probe` on **each** row.
The two probes must agree on the driver digest, metric, optional target
and the exact JSON of the runs. The joint question carries one observation.
Disagreeing probes, mixed journal scopes, duplicate locations, extra rows
and mismatched Git evidence stop the operation before output.

## Reading the answer

The pair command resolves each input again through the Git packer and
requires the same base, head, file and patch. The two verbatim quotations
are joined with one extra line feed in the supplied order. AML renders the
usual Git context with one copy of the patch. NoTorch sees one prompt.
The file receives one ordinary A/B decision.

In JSON, `source.kind` is `git-pair` and the schema is `jovovich.rule-pair/1`.
`source.first` and `source.second` each contain their own `rule_excerpt`,
Git `source` and optional AML `fact`. The pair ID binds the ordered source
record and AML context. The forward pass records the full input hash.
Two locations with identical wording still have separate receipts.

This entry point handles two single-file text inputs. Whole-PR profiles
continue to select one rule per path. Keep the paired file result separate
from the PR verdict. A different file can still raise a concern.
