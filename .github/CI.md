# Continuous checks and delivery

The workflow runs on pull requests, pushes to `main`, and manual dispatch.

| Runner | Compiler | Configuration |
|---|---|---|
| Ubuntu 24.04 | GCC 13 | Release, warnings as errors |
| Ubuntu 24.04 | Clang 18 | Debug, address and undefined-behavior sanitizers |
| macOS 15 | Apple Clang | Release, warnings as errors |

All jobs build the portable CPU implementation and run CTest. No GPU or serving
engine is tested. Actions are pinned to immutable revisions; repository access is
read-only and checkout credentials are not persisted. Tests must exist to pass.

After every test job succeeds on `main`, source delivery creates a Git archive,
extracts it into a clean directory, builds and tests the extracted source, and
uploads `source.tar.gz` with `SHA256SUMS`. Artifacts expire after 14 days. This is
continuous delivery of a tested source bundle, not an installed service or a
published package release. Pull requests do not run the delivery job.

The workflow becomes active when pushed to a GitHub repository with Actions
enabled. Configure branch protection to require the three test jobs before
merging. That repository setting is separate from this workflow file.

To reproduce a job locally with the appropriate compiler installed:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-13 \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror" -DBUILD_TESTING=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure --no-tests=error
```

For the sanitizer job, use `clang++-18`, `Debug`, and append
`-fsanitize=address,undefined -fno-omit-frame-pointer` to the compiler flags.

## Releases

Pushing a `vX.Y.Z` tag (or dispatching the release workflow with a tag name) runs
`release.yml`. It first checks that the tag matches the CMake project version,
reruns the three test configurations above, and then builds Release command-line
bundles for Linux x86-64, Linux arm64, and macOS arm64 with `cmake --install`.
Each bundle contains `bin/inf-failure`, the fixtures, and the documentation; the
packaged binary replays the stale fixture, reports the tagged version, and runs
reduce, bundle, and verify on the long fixture before it is archived. A source archive
is produced with `git archive`, extracted, built, and tested. The final job writes
`SHA256SUMS` and creates a **draft** GitHub release, which a maintainer reviews
and publishes by hand. Bundles are not signed or notarized, and only the
command-line tool is installed; the library and header are not packaged.
