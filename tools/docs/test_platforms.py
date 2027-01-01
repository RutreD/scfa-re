"""Tests for platforms.py: the marks of platform differences, their pages, and the count of unmarked branches."""

import contextlib
import io
import json
import os
import re
import subprocess
import tempfile
import unittest
from unittest import mock

import platforms

PLACE = platforms.ADDRESS + "math/nan-and-zero.md#minus"
MARK = (
    """/**
 * Text before it.
 *
 * GUARDED(sim-parity): a minus beside a product keeps
 *   its sign.
 * - **Place:**
 *   %s
 * - **Differs:** ARM64 turns it, x86 | x64 does not.
 * - **Right:** the sign of __x86__.
 * - **Use:** Minus<float>(a) * b
 * - **Never:** `-a * b`
 * - **Test:** Sign.MinusKeepsIt, and cmake/Check.cmake at each link
 *
 * Text behind it.
 */
"""
    % PLACE
)
STANDARD = "# A class\n\n- **Use:** x\n- **Never:** x\n- **Why:** x\n- **Check:** x\n"
ANDROID = "build/android-x64-release/scfa_sign_tests\nbin/scfa_sign_tests --all\nbin/scfa_sign_tests_more\n"


def tree(**changes):
    """A checkout in memory without a fault; `changes` gives files by a short name."""
    texts = {
        platforms.SIM_PATHS: "const SIM_PATHS = [\n  /^src\\/moho\\/(sim|unit)\\//,\n  /^src\\/lua\\//,\n];",
        platforms.SIM_SOURCES: 'set(_scfa_client_only_patterns\n  # "Drawing (all of it)".\n  "^moho/render/"\n  '
        '"^moho/task/(Window|Bar)\\\\.cpp$")\n\nset(_scfa_sim_patterns\n  "^moho/render/Decal\\\\.cpp$")\n\n',
        "src/platform/Sign.h": MARK,
        "src/moho/sim/A.cpp": "#if SCFA_ARCH_X64\n#elif SCFA_ARCH_ARM64\n#endif\n",
        "tests/sign/SignTests.cpp": "TEST(\n  Sign,\n  MinusKeepsIt\n)\n{}\nTEST(Sign, FastIsEqual) {}\n",
        "tests/sign/CMakeLists.txt": "add_executable(scfa_sign_tests\n  # Two (or more) files.\n  SignTests.cpp)\n",
        "cmake/Check.cmake": "",
        ".github/workflows/android-sim.yml": ANDROID,
        platforms.COUNTS: json.dumps({"branches": {"src/moho/sim/A.cpp": 2}}),
        platforms.MAP: "# The map\n",
        **{platforms.FOLDER + name + ".md": STANDARD for name in platforms.CLASSES},
    }
    names = {"owner": "src/platform/Sign.h", "sim": "src/moho/sim/A.cpp", "more": "src/moho/unit/B.cpp"}
    texts.update({names.get(name, name): text for name, text in changes.items()})
    return texts


class Marks(unittest.TestCase):
    def test_a_mark_is_read_whole_and_ends_where_its_comment_goes_on(self):
        (mark,) = platforms.marks_of(MARK)
        self.assertEqual(mark.sentence, "a minus beside a product keeps its sign.")
        self.assertEqual(mark.place, ("math/nan-and-zero", "minus"))
        self.assertEqual(mark.fields["Test"], "Sign.MinusKeepsIt, and cmake/Check.cmake at each link")

    def test_line_comments_and_cmake_have_the_same_form(self):
        for prefix in ("// ", "  # "):
            lines = [line[3:] for line in MARK.split("\n")[3:12]]
            (mark,) = platforms.marks_of("\n".join(prefix + line for line in lines) + "\ncode();\n")
            self.assertEqual(mark.place, ("math/nan-and-zero", "minus"))
            self.assertEqual(sorted(mark.fields), ["Differs", "Never", "Place", "Right", "Test", "Use"])

    def test_a_mark_of_another_rule_stays_out(self):
        self.assertEqual(
            platforms.marks_of("// GUARDED(sim-parity): a margin.\n//   Why: x\n// GUARDED(speed): y\n"), []
        )

    def test_a_whole_checkout_has_no_fault(self):
        self.assertEqual(platforms.problems(tree()), [])


class Faults(unittest.TestCase):
    def found(self, words, **changes):
        found = platforms.problems(tree(**changes))
        self.assertTrue(any(words in text for text in found), found)

    def test_a_field_that_is_missing_or_unknown(self):
        self.found("has no **Right:**", owner=MARK.replace("**Right:** the sign of __x86__.", "**Right:**"))
        self.found("no field **Because:**", owner=MARK.replace("**Never:**", "**Because:**"))
        self.found("has no **Never:**", owner=MARK.replace("**Never:**", "**Because:**"))

    def test_a_place_that_is_no_class(self):
        self.found("Place is not", owner=MARK.replace("math/nan-and-zero.md", "math/other.md"))
        self.found("Place is not", owner=MARK.replace(PLACE, "math/nan-and-zero.md#minus"))
        self.found("Place is not", more="// GUARDED(platform): something differs.\n")
        self.found("Place is not", more=MARK.replace("- **Place:**\n *   " + PLACE, "nothing more."))
        self.found("Place is not", more="// GUARDED(sim-parity): https://example.org/x.md#y\n")

    def test_a_second_owner(self):
        self.found("has its owner in src/", more=MARK)

    def test_a_test_or_a_check_that_is_gone(self):
        self.found("there is no test Sign.Other", owner=MARK.replace("MinusKeepsIt", "Other"))
        self.found("there is no file cmake/Gone.cmake", owner=MARK.replace("Check.cmake", "Gone.cmake"))
        self.found("names no test", owner=MARK.replace("Sign.MinusKeepsIt, and cmake/Check.cmake at each link", "yes"))
        self.found("there is no test Sign.Gone", more="// GUARDED(sim-parity): equal results, shown by Sign.Gone\n")

    def test_neither_a_test_nor_a_gap_or_a_gap_without_an_issue(self):
        self.found("needs a **Test:**", owner=MARK.replace("**Test:**", "**Never:**"))
        self.found("not the address of an issue", owner=MARK.replace("**Test:** ", "**Gap:** later, "))

    def test_an_address_that_nobody_owns(self):
        self.found("no mark owns", more="// GUARDED(sim-parity): " + PLACE.replace("#minus", "#plus") + "\n")

    def test_a_page_without_its_standard(self):
        page = platforms.FOLDER + "math/simd.md"
        self.found(page + ": its standard does not say **Never:**", **{page: STANDARD.replace("**Never:**", "")})


class Branches(unittest.TestCase):
    def found(self, **changes):
        return platforms.problems(tree(**changes))

    def test_a_new_branch_is_refused_in_the_simulation_alone(self):
        (text,) = self.found(more="\n#ifdef _WIN32\n#endif\n")
        self.assertIn("src/moho/unit/B.cpp: 1 branches for a platform have no mark, and 0 are known. Lines 2.", text)
        self.assertEqual(self.found(**{"src/moho/render/C.cpp": "#ifdef _WIN32\n#endif\n"}), [])
        self.assertEqual(self.found(more="#if defined(DEBUG)\n#endif\n"), [])

    def test_code_of_the_simulation_outside_of_those_folders_counts(self):
        branch = "#ifdef _WIN32\n#endif\n"
        for name in ("task/Thread.cpp", "task/Thread.h", "render/Decal.cpp"):
            self.assertEqual(len(self.found(**{"src/moho/" + name: branch})), 1, name)
        for name in ("src/moho/task/Window.cpp", "src/moho/task/Bar.h", "src/platform/Any.cpp", "src/server/Room.cpp"):
            self.assertEqual(self.found(**{name: branch}), [], name)

    def test_a_raw_form_is_refused_in_the_simulation_alone(self):
        for line, word in (
            ("  const int cap = std::atoi(text);", "atoi"),
            ("  return static_cast<float>(::atof (text));", "atof"),
            ('  if (::sscanf_s(text, "%f", &value) == 1) {', "sscanf_s"),
            ("  std::setlocale(LC_ALL, name);", "setlocale"),
            ("  const unsigned long pid = std::strtoul(text, nullptr, 10);", "strtoul"),
        ):
            code = "int a;\n%s\n" % line
            (fault,) = platforms.problems(tree(more=code))
            self.assertIn("src/moho/unit/B.cpp:2: `%s` gives another result" % word, fault)
            self.assertIn("docs/platforms/data/text-and-numbers.md", fault)
            self.assertEqual(platforms.problems(tree(**{"src/moho/render/Window.cpp": code})), [])

    def test_the_simulation_asks_for_no_window_and_no_key(self):
        for word in ("SDL_GetWindowSize", "GetAsyncKeyState", "GetCursorPos", "GetSystemMetrics"):
            code = "int a = %s(b);\n" % word
            (fault,) = platforms.problems(tree(more=code))
            self.assertIn("src/moho/unit/B.cpp:1: `%s`" % word, fault)
            self.assertIn("docs/platforms/system/window-and-input.md", fault)
            self.assertEqual(platforms.problems(tree(**{"src/moho/render/Window.cpp": code})), [])

    def test_what_only_looks_like_a_raw_form_stays(self):
        code = (
            "// atoi(text) has a long\n/**\n * strtod(text, end) of Windows\n */\n"
            "int a = 1; // as atoi(text)\nauto b = std::strtoll(text, &end, 10);\nint c = platform::ReadInt(text);\n"
            "list.atoi(text);\nMyatoi(text);\nint atoi = 1;\n"
        )
        self.assertEqual(platforms.problems(tree(more=code)), [])

    def test_a_file_that_may_have_it_has_it(self):
        name = "src/lua/LuaObjectIoLib.inl"
        self.assertEqual(platforms.problems(tree(**{name: 'std::fscanf(file, "%lf", &value);\n'})), [])
        (fault,) = platforms.problems(tree(**{name: "int a;\n"}))
        self.assertIn("Take it out of RAW", fault)
        (fault,) = platforms.problems(
            tree(**{name: 'std::fscanf(file, "%lf", &value);\nstd::setlocale(LC_ALL, name);\n'})
        )
        self.assertIn(":2: `setlocale`", fault)

    def test_random_numbers_of_the_system_are_refused(self):
        for line in ("int a = std::rand();\n", "srand(7);\n"):
            (fault,) = platforms.problems(tree(**{"src/moho/sim/A.cpp": line}))
            self.assertIn("CRandomStream", fault)
        self.assertEqual(platforms.problems(tree(**{"src/moho/sim/A.cpp": "int a = Brand(1) + math_rand(2);\n"})), [])

    def test_what_reads_the_same_texts_is_looked_at_too(self):
        for name in ("src/moho/net/Lobby.cpp", "src/scfa/core/reflection/Types.cpp"):
            (fault,) = platforms.problems(tree(**{name: "int uid = std::atoi(text);\n"}))
            self.assertIn(name + ":1: `atoi`", fault)

    def test_one_more_in_a_file_that_has_some_is_refused(self):
        (text,) = self.found(sim="#if SCFA_ARCH_X64\n#elif SCFA_ARCH_ARM64\n#endif\n#if SCFA_PLATFORM_LINUX\n#endif\n")
        self.assertIn("3 branches", text)

    def test_each_form_of_a_mark_stands_for_the_branch_behind_it(self):
        branch = "#if SCFA_ARCH_X64\n" + "a();\n" * 30 + "#elif SCFA_ARCH_ARM64\n#endif\n"
        for mark in (PLACE, "equal results, shown by Sign.FastIsEqual"):
            self.assertEqual(self.found(more="// GUARDED(sim-parity): " + mark + "\n" + branch), [])
        self.assertEqual(len(self.found(more="// GUARDED(speed): fast.\n" + branch)), 1)

    def test_the_address_behind_an_if_is_a_mark(self):
        branch = "#if SCFA_PLATFORM_WINDOWS // %s\nint a;\n#endif\n"
        taking_part = tree(more=branch % "math/nan-and-zero#minus")
        self.assertEqual(platforms.problems(taking_part), [])
        page = platforms.pages(taking_part)[platforms.FOLDER + "math/nan-and-zero.md"]
        self.assertIn("[`B.cpp`]", page)
        self.assertIn("no mark owns", " ".join(platforms.problems(tree(more=branch % "math/nan-and-zero#plus"))))

    def test_one_mark_can_stand_for_a_whole_file(self):
        mark = "// GUARDED(sim-parity): all of this file:\n// %s\n" % PLACE
        branches = "#if SCFA_ARCH_X86\nint a;\n#endif\n"
        self.assertEqual(platforms.problems(tree(more=branches + mark + branches)), [])
        self.assertNotEqual(platforms.problems(tree(more=branches + mark.replace("minus", "plus") + branches)), [])

    def test_a_branch_that_computes_nothing_needs_no_mark(self):
        for inside in (
            "#include <a.h>\n\n#pragma warning(push) // why",
            "/**\n * Why.\n */\nstatic_assert(\n  sizeof(A) == 8,\n  \"why\"\n);",
            "#include <a.h>\n#else\n#if B\n#include <b.h>\n#endif",
        ):
            self.assertEqual(platforms.unmarked("#if SCFA_ARCH_X86\n%s\n#endif\nint a;\n" % inside, []), [], inside)
        for inside in (
            "#include <a.h>\nint a;",
            "#include <a.h>\n#else\nint a;",
            "#define NAME 1",
            "static_assert(true);\nint a;",
            "*place = 1;",
            "/* why */ int a;",
        ):
            self.assertEqual(platforms.unmarked("#if SCFA_ARCH_X86\n%s\n#endif\n" % inside, []), [1], inside)

    def test_a_faster_path_that_names_its_switch_needs_no_mark(self):
        defined = """TConVar<bool> gVariable(
  "sim_Fast",
  "Skips what " "is known.",
  &sim_Fast
);
TConVar<bool> gOther("ui_Fast", "Draws.", &ui_Fast);
"""
        self.assertEqual(platforms.switches({"src/a.cpp": defined}), {"sim_Fast": "Skips what is known."})

        def left(text):
            return platforms.counted(tree(more=text, **{"src/a.cpp": defined}), {})[platforms.BRANCHES].get(
                "src/moho/unit/B.cpp"
            )

        self.assertIsNone(left("#if SCFA_ARCH_64BIT // sim_Fast\nint a;\n#endif\n"))
        self.assertIsNone(left("#if INTPTR_MAX == INT32_MAX\nint a;\n// sim_Fast: why\n#endif\n"))
        self.assertEqual(left("#if SCFA_ARCH_64BIT // sim_Slow\nint a;\n#endif\n"), [1])
        self.assertEqual(left("#if SCFA_ARCH_64BIT // ui_Fast\nint a;\n#endif\n"), [1])
        self.assertEqual(left("#if SCFA_PLATFORM_WINDOWS // sim_Fast\nint a;\n#endif\n"), [1])
        self.assertEqual(left("#if SCFA_ARCH_64BIT\nint a;\n#else\nint sim_Fast;\n#endif\n"), [1])
        self.assertEqual(left("#if SCFA_ARCH_64BIT\nint a;\n%sint sim_Fast;\n#endif\n" % ("\n" * 9)), [1])

    def test_the_page_of_the_faster_paths_has_each_switch_with_its_tests(self):
        texts = tree(
            more="#if SCFA_ARCH_64BIT // sim_Fast\nint a;\n#endif\n#if SCFA_ARCH_64BIT // sim_Quick\nint b;\n#endif\n",
            **{
                "src/a.cpp": 'TConVar<bool> a("sim_Fast", "", &a);\nTConVar<int> b("sim_Quick", "", &b);\n',
                "tests/fast/FastTests.cpp": "moho::sim_Fast = false;",
            },
        )
        page = platforms.pages(texts)[platforms.FASTER]
        self.assertIn("2 switches, 1 of them named by a test.", page)
        self.assertRegex(page, r"\| `sim_Fast` \| \[`B\.cpp`\]\([^)]*\) 1 \| \[`FastTests\.cpp`\]")
        self.assertRegex(page, r"\| `sim_Quick` \| \[`B\.cpp`\]\([^)]*\) 1 \| games only \|")

    def test_a_mark_stands_for_what_begins_behind_it_and_no_more(self):
        mark, branch = "// GUARDED(sim-parity): " + PLACE + "\n", "#if SCFA_ARCH_X64\n#endif\n"
        for covered in (
            mark + "void F()\n{\n  a();\n" + branch + "}\n",
            "void F()\n{\n  " + mark + "  a();\n" + branch + "}\n",
            mark + "\n#if DEBUG\n" + branch + "#endif\n",
            "#if SCFA_ARCH_X64\n" + mark + "a();\n#else\n#endif\n",
        ):
            self.assertEqual(self.found(more=covered), [], covered)
        for behind in (
            mark + branch + branch,
            mark + "void F()\n{\n}\n" + branch,
            "void F()\n{\n  " + mark + "  a();\n}\n" + branch,
        ):
            self.assertEqual(len(self.found(more=behind)), 1, behind)

    def test_a_count_falls_and_never_rises(self):
        def counts(texts):
            return json.loads(platforms.pages(texts)[platforms.COUNTS])["branches"]

        self.assertEqual(counts(tree(sim="#if SCFA_ARCH_X64\n#endif\n")), {"src/moho/sim/A.cpp": 1})
        self.assertEqual(counts(tree(sim="")), {})
        self.assertEqual(counts(tree(sim="#if SCFA_ARCH_X64\n#endif\n" * 3)), {"src/moho/sim/A.cpp": 2})
        self.assertEqual(counts(tree(more="#ifdef _WIN32\n#endif\n")), {"src/moho/sim/A.cpp": 2})

    def test_a_count_raised_or_deleted_by_hand_is_found_in_the_commit_before(self):
        before, two = tree().get, "#if SCFA_ARCH_X64\n#elif SCFA_ARCH_ARM64\n#endif\n"
        by_hand = {platforms.COUNTS: json.dumps({"branches": {"src/moho/sim/A.cpp": 3, "src/moho/unit/B.cpp": 2}})}
        raised = tree(sim=two + "#ifdef _WIN32\n#endif\n", more=two, **by_hand)
        self.assertEqual(platforms.problems(raised), [])
        first, second = platforms.raised(raised, before)
        self.assertIn("src/moho/sim/A.cpp: 3 branches for a platform have no mark, and the commit before has 2", first)
        self.assertIn(
            "src/moho/unit/B.cpp: 2 branches for a platform have no mark, and the commit before has 0", second
        )
        del raised[platforms.COUNTS]
        self.assertEqual(len(platforms.raised(raised, before)), 2)

    def test_what_the_commit_before_had_is_not_raised(self):
        before = tree()
        self.assertEqual(platforms.raised(before, before.get), [])
        moved = tree(**{"src/moho/unit/A.cpp": before["src/moho/sim/A.cpp"]})
        del moved["src/moho/sim/A.cpp"]
        self.assertEqual(platforms.raised(moved, before.get), [])
        # A folder that this program did not look at then.
        before["src/moho/task/T.cpp"] = "#ifdef _WIN32\n#endif\n"
        self.assertEqual(platforms.raised(before, before.get), [])
        self.assertEqual(platforms.raised(tree(), {}.get), [])

    def test_a_new_raw_form_needs_a_mark(self):
        clock = "auto now = std::chrono::steady_clock::now();\n"
        place = platforms.ADDRESS + "system/time.md#minus"
        kind = "system/time"
        # Without a count of its kind each file has what it has; the commit before then says what is new.
        first = tree(sim=clock)
        self.assertEqual(platforms.problems(first), [])
        self.assertEqual(json.loads(platforms.pages(first)[platforms.COUNTS])["raw"][kind], {"src/moho/sim/A.cpp": 1})
        known = {platforms.COUNTS: json.dumps({"branches": {}, "raw": {kind: {"src/moho/sim/A.cpp": 1}}})}
        (text,) = platforms.problems(tree(sim=clock + clock, **known))
        self.assertIn("src/moho/sim/A.cpp: 2 raw forms of system/time have no mark, and 1 are known. Lines 1, 2.", text)
        self.assertIn("Write the number of the tick, or give the new one a mark", text)
        for good in ("// " + clock, "// GUARDED(sim-parity): " + place + "\n" + clock, "f(); // steady_clock\n"):
            self.assertEqual(platforms.counted(tree(sim=clock + good, **known), {})["math/simd"], {})
            texts = tree(sim=clock + good, **known)
            found = platforms.counted(texts, platforms.owners(texts))[kind]
            self.assertEqual(found, {"src/moho/sim/A.cpp": [1]}, good)
        other = tree(sim=clock + "// GUARDED(sim-parity): " + PLACE + "\n" + clock, **known)
        self.assertEqual(len(platforms.counted(other, platforms.owners(other))[kind]["src/moho/sim/A.cpp"]), 2)

    def test_a_raised_count_of_a_raw_form_is_found_in_the_commit_before(self):
        clock = "auto now = std::chrono::steady_clock::now();\n"
        before, after = tree(sim=clock), tree(sim=clock + clock)
        (text,) = platforms.raised(after, before.get)
        self.assertIn("2 raw forms of system/time have no mark, and the commit before has 1", text)
        self.assertEqual(platforms.raised(before, before.get), [])

    def test_the_programs_around_the_simulation_are_counted_for_their_texts(self):
        line = "const int uid = std::atoi(text.c_str());\n"
        texts = tree(sim=line, **{"src/server/S.cpp": line + "platform::ReadInt(text);\n", "src/editor/E.cpp": line})
        self.assertEqual(platforms.counted(texts, {})["data/text-and-numbers"], {"src/server/S.cpp": [1]})
        self.assertIn("src/moho/sim/A.cpp:1: `atoi`", platforms.raw_forms(texts)[0])
        time = tree(**{"src/server/S.cpp": "auto now = std::chrono::steady_clock::now();\n"})
        self.assertEqual(platforms.counted(time, {})["system/time"], {})

    def test_each_raw_form_that_is_counted(self):
        for kind, line in (
            ("data/types-and-layout", "long count = 1;"),
            ("data/types-and-layout", "auto a = static_cast<unsigned long>(b);"),
            ("math/conversions", "int a = static_cast<int>(std::floor(b));"),
            ("math/conversions", "a = static_cast<std::int32_t>(std::ceil(b * 0.5f));"),
            ("math/simd", "a = _mm_add_ps(a, b);"),
            ("system/network", "const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);"),
            ("system/network", "WSARecvFrom(a, &b, 1, &c, &d, e, f, g, nullptr);"),
            ("math/simd", "a = vaddq_f32(a, b);"),
            ("math/simd", "a = vld1q_f32(p);"),
            ("math/math-library", "std::random_device device;"),
            ("math/math-library", "std::uniform_int_distribution<int> any(1, 6);"),
            ("order/containers-and-sorting", "std::sort(a.begin(), a.end());"),
            ("order/containers-and-sorting", "std::nth_element(a, b, c);"),
            ("system/files-and-paths", "for (auto& f : std::filesystem::directory_iterator(p))"),
            ("system/files-and-paths", "FindFirstFileW(a, &b);"),
            ("system/time", "const auto t = GetTickCount64();"),
            ("system/time", "t = std::time(nullptr);"),
            ("system/time", "scfa::time::Timer timer;"),
            (None, "long long a; unsigned long long b; long double c; bool long_ago; round(a);"),
            (None, "int a = fa::FloorToIntX87(b); int c = static_cast<int>(d); link.socket(); mSocket(a);"),
            (None, "std::stable_sort(a, b); fa::sort(a, b); value_f32 = visit_all(s32);"),
        ):
            found = platforms.counted(tree(sim=line + "\n"), {})
            self.assertEqual([name for name in platforms.COUNTED if found[name]], [kind] if kind else [], line)

    def test_a_file_that_moved_keeps_its_count(self):
        texts = tree(**{"src/moho/unit/A.cpp": tree()["src/moho/sim/A.cpp"]})
        del texts["src/moho/sim/A.cpp"]
        self.assertEqual(platforms.problems(texts), [])


class TheCommitBefore(unittest.TestCase):
    """The check as Check files runs it, on a clone with one commit alone, as a checkout of GitHub is."""

    def setUp(self):
        folder = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.origin, self.here = os.path.join(folder.name, "origin"), os.path.join(folder.name, "here")
        self.git("init", "--quiet", self.origin)
        # GitHub gives each commit by its name.
        self.git("-C", self.origin, "config", "uploadpack.allowAnySHA1InWant", "true")
        self.first = self.commit(tree())
        self.commit(tree(owner=MARK + "\n"))

    def git(self, *words):
        return subprocess.run(["git", *words], check=True, capture_output=True, encoding="utf-8").stdout.strip()

    def commit(self, texts):
        """Commits the texts with the pages that `render` makes of them."""
        texts = {**texts, **platforms.pages(texts)}
        for name, text in texts.items():
            path = os.path.join(self.origin, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8", newline="\n") as file:
                file.write(text)
        self.git("-C", self.origin, "add", "--all")
        self.git("-C", self.origin, "-c", "user.name=a", "-c", "user.email=a@b", "commit", "--quiet", "-m", "a")
        return self.git("-C", self.origin, "rev-parse", "HEAD")

    def check(self, base):
        """The verdict and the words of the check for a new checkout; `base` is what the workflow gives."""
        self.git("clone", "--quiet", "--depth=1", "--no-local", "file://" + self.origin.replace("\\", "/"), self.here)
        self.git("-C", self.here, "remote", "set-branches", "origin", "none")
        for name in self.git("-C", self.here, "for-each-ref", "--format=%(refname)", "refs/remotes").split():
            self.git("-C", self.here, "update-ref", "--no-deref", "-d", name)
        said = io.StringIO()
        with mock.patch.dict(os.environ), mock.patch.object(platforms, "ROOT", self.here):
            os.environ.pop(platforms.BASE, None)
            if base is not None:
                os.environ[platforms.BASE] = base
            with contextlib.redirect_stdout(said):
                return platforms.render(True), said.getvalue()

    def raise_by_hand(self):
        """A new branch without a mark, and the count in the same change raised to fit."""
        texts = tree(more="#ifdef _WIN32\n#endif\n")
        texts[platforms.COUNTS] = json.dumps({"branches": {"src/moho/sim/A.cpp": 2, "src/moho/unit/B.cpp": 1}})
        self.commit(texts)

    def test_a_lawful_change_passes_and_the_commit_is_named(self):
        self.assertEqual(
            self.check(self.first), (0, "The counts of what has no mark are compared with those of %s.\n" % self.first)
        )

    def test_a_new_branch_without_a_mark_is_refused(self):
        self.raise_by_hand()
        verdict, said = self.check(self.first)
        self.assertEqual(verdict, 1)
        self.assertIn("src/moho/unit/B.cpp: 1 branches for a platform have no mark, and the commit before has 0", said)

    def test_a_commit_that_is_asked_for_and_not_there_fails_the_check(self):
        for base, why in (
            ("", "BASE_COMMIT is '', which names no commit"),
            ("0" * 40, "which names no commit"),
            ("master", "BASE_COMMIT is 'master', which names no commit"),
            ("1" * 40, "BASE_COMMIT is %s, which origin does not give" % ("1" * 40)),
        ):
            with self.subTest(base):
                self.here += "x"
                verdict, said = self.check(base)
                self.assertEqual(verdict, 1)
                self.assertIn("were compared with nothing: ", said)
                self.assertIn(why, said)

    def test_on_a_computer_without_master_the_rest_is_checked(self):
        verdict, said = self.check(None)
        self.assertEqual(verdict, 0)
        self.assertIn("There is no origin/master here", said)

    def test_the_workflow_has_a_commit_for_each_event_that_starts_it(self):
        text = platforms.read(".github/workflows/check-files.yml")
        events = re.findall(r"^  (\w+):", re.search(r"^on:\n((?:  .*\n)+)", text, re.MULTILINE).group(1), re.MULTILINE)
        commits = {"push": "github.event.before", "pull_request": "github.event.pull_request.base.sha"}
        self.assertEqual(sorted(events), sorted([*commits, "workflow_dispatch"]))
        step = re.search(r"- id: before\n((?: {8}.*\n)+)", text).group(1)
        given = re.search(r"BEFORE: \$\{\{ (.*) \}\}", step).group(1).split(" || ")
        self.assertEqual(sorted(given), sorted(commits.values()))
        self.assertIn('if [ -z "$BEFORE" ]; then BEFORE=$(gh api "$COMPARED"', step)  # by hand
        self.assertIn("BASE_COMMIT: ${{ steps.before.outputs.commit }}\n", text)


class Pages(unittest.TestCase):
    def page(self, **changes):
        return platforms.pages(tree(**changes))[platforms.FOLDER + "math/nan-and-zero.md"]

    def test_a_place_has_its_row_its_test_and_the_systems_that_ran_it(self):
        page = self.page(more="// GUARDED(sim-parity): " + PLACE + "\n")
        self.assertTrue(page.startswith(STANDARD))
        self.assertIn("### Minus\n\nA minus beside a product keeps its sign.\n", page)
        self.assertIn(
            "| **Place** | [`Sign.h`](../../../src/platform/Sign.h), [`B.cpp`](../../../src/moho/unit/B.cpp) |", page
        )
        self.assertIn(
            "| **Test** | [`Sign.MinusKeepsIt`](../../../tests/sign/SignTests.cpp), and "
            "[`Check.cmake`](../../../cmake/Check.cmake) at each link. GitHub runs it on Linux x64, Android x64, "
            "ARM64 with Android's C library |",
            page,
        )
        self.assertIn("## Gaps\n\nNone known.\n", page)

    def test_each_test_has_its_own_systems(self):
        page = self.page(
            owner=MARK.replace("Sign.MinusKeepsIt,", "Sign.MinusKeepsIt, Fast.IsEqual, Lost.IsNowhere"),
            **{
                "tests/fast/FastTests.cpp": "TEST(Fast, IsEqual) {}\n",
                "tests/fast/LostTests.cpp": "TEST(Lost, IsNowhere) {}\n",
                "tests/CMakeLists.txt": "add_executable(scfa_fast_tests fast/FastTests.cpp)\n",
                ".github/workflows/macos-vulkan.yml": "run: make --target scfa_a_tests scfa_fast_tests\n",
            },
        )
        self.assertIn(
            "GitHub runs `Sign.MinusKeepsIt` on Linux x64, Android x64, ARM64 with Android's C library; `Fast.IsEqual` "
            "on macOS ARM64; `Lost.IsNowhere` on no system |",
            page,
        )

    def test_a_filter_leaves_a_test_out(self):
        for chosen, runs in (("Other.*:Sign.Minus*", True), ("Other.*", False)):
            android = "run: bin/scfa_sign_tests --gtest_filter='%s'\n" % chosen
            tests = platforms.Tests(tree(**{".github/workflows/android-sim.yml": android}))
            self.assertEqual("ARM64 with Android's C library" in tests.systems("Sign.MinusKeepsIt"), runs)

    def test_code_in_a_comment_is_shown_as_it_stands(self):
        page = self.page()
        self.assertIn("| **Use** | Minus&lt;float>(a) \\* b |", page)
        self.assertIn("| **Never** | `-a * b` |", page)
        self.assertIn("x86 \\| x64", page)
        self.assertIn("\\_\\_x86\\_\\_", page)

    def test_a_gap_stands_apart_with_its_issue(self):
        issue = "https://github.com/Draiget/scfa-re/issues/7"
        page = self.page(
            owner=MARK.replace("**Test:** Sign.MinusKeepsIt, and cmake/Check.cmake at each link", "**Gap:** " + issue)
        )
        self.assertIn("## Places\n\nNone yet.\n", page)
        self.assertIn("| **Gap** | [#7](%s) |" % issue, page.split("## Gaps")[1])

    def test_the_map_counts_places_gaps_and_branches(self):
        made = platforms.pages(tree())[platforms.MAP]
        self.assertIn("| Math | [A class](math/nan-and-zero.md) | 1 | 0 |", made)
        self.assertIn("| `src/moho/sim` | 2 |", made)
        self.assertIn("The marks name 1 tests.", made)
        self.assertIn("| Linux x64 | 1 |", made)
        self.assertIn("| macOS ARM64 | 0 |", made)

    def test_what_is_written_stays_the_same_when_written_again(self):
        texts = tree()
        texts.update(platforms.pages(texts))
        self.assertEqual({name: texts[name] for name in platforms.pages(texts)}, platforms.pages(texts))


if __name__ == "__main__":
    unittest.main()
