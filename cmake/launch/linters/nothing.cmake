# The kinds that no program here looks at, with the reason. A language that gets one leaves this file for its own.
scfa_lint_nothing(WHY "`format` and .github/workflows/format-check.yml look at C++"
  FILES "*.c" "*.cpp" "*.h" "*.hpp" "*.inl" "*.inc" .clang-format .clang-tidy .clangd)
scfa_lint_nothing(WHY "the compiler of the build reads them, and no maintained linter does"
  FILES "*.S" "*.asm" "*.rc" "*.manifest" "*.hlsl" "*.hlsli" "*.fx"
    tools/architecture-guard/adapters/outbound/store/schema/KeptFacts.fbs) # compiled with the program that reads it
# GUARDED(lint): gersemi, the only maintained formatter of CMake, was tried here (0.30.0) and left out.
#   Why: it writes each word of a longer command line on a line of its own: 1,900 more lines in the files of launch
#     alone, and `ctest --test-dir <folder> --parallel <jobs>` is no line any more that one can read or search.
#   To change it: try the newer version on cmake/launch/checks, then give CMake a file of its own here.
# GUARDED(lint): these were tried on the whole project on 2026-12-29 and left out (#902).
#   Why: they report style by the thousand, and of the few faults among it the tests find the ones that matter.
#     Markdown, rumdl 0.4.4: 12,809 findings; its 4 dead links are now found by GuideRules.EachLinkLeadsSomewhere
#     Lua, selene 0.33.0: 8,517 errors and 78 files that it cannot read, as the game's Lua has words of its own
#     YAML, ryl 0.31.0: 2,600 lines about spaces, where yamlfmt lays out the workflows already
#     web pages, biome 2.6.12, and Dockerfiles, hadolint 2.18.0: matters of style
#   To change it: try the newer version, and give the kind a file of its own here when it finds faults.
scfa_lint_nothing(WHY "no maintained linter reads CMake: tests/launch has rules for the faults that we had"
  FILES "*.cmake" CMakeLists.txt)
scfa_lint_nothing(WHY "no maintained linter reads batch files: tests/launch has rules for those of launch"
  FILES "*.bat" "*.cmd")
scfa_lint_nothing(WHY "the game reads its own Lua, whose words a linter for plain Lua takes for mistakes"
  FILES "*.lua")
scfa_lint_nothing(WHY "go vet and staticcheck look at whole packages: .github/workflows/game-hosting.yml runs them"
  FILES "*.go" go.mod go.sum)
scfa_lint_nothing(WHY "the build of the Android app reads them, and stops at a mistake"
  FILES "*.java" "*.kts" "*.properties")
scfa_lint_nothing(WHY "pages that people look at in a browser: `npm run check` in tools/dashboard looks at its types"
  FILES "*.ts" "*.js" "*.css" "*.html")
scfa_lint_nothing(WHY "texts for people, which the review reads. tests/launch/GuideRules.cpp follows their links"
  FILES "*.md" "*.txt" LICENSE)
scfa_lint_nothing(WHY "data and settings, which the program that reads them refuses when they are wrong"
  FILES "*.json" "*.pem" "*.yaml" "*.yml" "*.toml" "*.xml" "*.tsv" "*.sets" "*.matches" "*.service" "*.example" "*.in"
    "*.dockerignore" Dockerfile .editorconfig .shellcheckrc .git-blame-ignore-revs .gitattributes .gitignore .gitmodules
    CODEOWNERS architecture.module)
scfa_lint_nothing(WHY "changes to the code of others, exactly as git applies them"
  FILES "*.patch")
scfa_lint_nothing(WHY "pictures and packed data, which have no text"
  FILES "*.bin" "*.dds" "*.gz" "*.ico" "*.jpg" "*.pdf" "*.png" "*.profdata" "*.svg" "*.zip")
