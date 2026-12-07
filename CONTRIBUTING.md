# Branch and release flow

`main` contains accepted, finalized tickets. `dev` integrates the next changes.
Start each ticket branch from the current `dev` branch, using a name such as
`codex/003-disk-manager`.

1. Implement and test the ticket on its branch. Keep benchmark results and the
   exact workload with performance claims.
2. Open a pull request from the ticket branch into `dev`. Review the diff and
   wait for the CMake/CTest check before merging.
3. Once the integrated work meets its ticket acceptance criteria, open a pull
   request from `dev` into `main`. Review and test that release before merging.
4. After the release merges, bring the new `main` merge commit back into `dev`
   through a pull request. This keeps `dev` current for the next release check.
5. Delete merged ticket branches after their commits are reachable from `dev`
   or `main`. Keep unmerged work until it is accounted for.

Local verification from the repository root:

```sh
cmake -S Project -B Project/build -DAGENT_STORAGE_BUILD_TESTS=ON -DCMAKE_CXX_FLAGS=-Werror
cmake --build Project/build -j2
ctest --test-dir Project/build --output-on-failure
```

Do not treat a page-format or disk-manager microbenchmark as a whole-system
result. Report the machine, filesystem, workload, sample count, durability
policy, and baseline beside any latency percentiles.
