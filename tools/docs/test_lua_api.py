"""Tests for lua_api.py: reading the engine's Lua function registrations and writing the reference from them."""

import io
import tarfile
import unittest
from types import MappingProxyType
from unittest import mock

import lua_api

SOURCE = r"""
namespace {
  constexpr const char* kUnitGetArmyName = "GetArmy";
  const char kUnitClass[] = "Unit";
  constexpr const char* kUnitGetArmyHelp = "army = unit:GetArmy() "
    "- the unit's army, a \"number\"";
}
CScrLuaInitForm* func_UnitGetArmy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(), kUnitGetArmyName, &moho::cfunc_UnitGetArmy,
    &CScrLuaMetatableFactory<Unit>::Instance(), kUnitClass, kUnitGetArmyHelp
  );
  return &binder;
}
static CScrLuaBinder sky(
  moho::SCR_UserLuaInitSet(), "Sky_Set", &Binding<&SkyBody>, nullptr, "<global>",
  "Sky_Set(name, a|b) - picks the sky, (with brackets, and a comma)"
);
#if SCFA_PLATFORM_WINDOWS
static CScrLuaBinder sky2(moho::SCR_UserLuaInitSet(), "Sky_Set", &Binding<&OtherBody>, nullptr, "<global>", "twice");
#endif
static CScrLuaBinder lost(moho::SCR_CoreLuaInitSet(), kNowhere, &cfunc_X, nullptr, "<global>", "no name to read");
"""


def functions():
    return lua_api.extract([("src/a.cpp", SOURCE)])


class CommitSources(unittest.TestCase):
    def test_nothing_of_the_archive_is_left_unread_when_git_is_waited_for(self):
        # An archive comes in records of 20 blocks of 512 bytes. A header and 18 blocks of text put the end marker's
        # first block last in its record, and tarfile stops there: git, writing the record after it, would wait forever.
        text = "x" * (18 * 512)
        archive = io.BytesIO()
        with tarfile.open(fileobj=archive, mode="w", format=tarfile.USTAR_FORMAT) as tar:
            member = tarfile.TarInfo("src/One.cpp")
            member.size = len(text)
            tar.addfile(member, io.BytesIO(text.encode()))
        self.assertEqual(len(archive.getvalue()), 2 * 10240)
        archive.seek(0)
        unread = []
        git = mock.Mock(stdout=archive, wait=lambda: unread.append(len(archive.getvalue()) - archive.tell()))
        with mock.patch.object(lua_api.subprocess, "Popen", return_value=git):
            self.assertEqual(list(lua_api.commit_sources("HEAD")), [("src/One.cpp", text)])
        self.assertEqual(unread, [0])


class Extract(unittest.TestCase):
    def test_a_registration_is_read_with_its_constants_followed(self):
        found, _ = functions()
        unit = next(entry for entry in found if entry["name"] == "GetArmy")
        self.assertEqual((unit["state"], unit["class"], unit["file"]), ("sim", "Unit", "src/a.cpp"))
        self.assertEqual(unit["help"], "army = unit:GetArmy() - the unit's army, a \"number\"")
        self.assertEqual(unit["function"], "cfunc_UnitGetArmy")

    def test_a_global_function_has_no_class_and_commas_in_its_help_stay(self):
        found, _ = functions()
        sky = next(entry for entry in found if entry["name"] == "Sky_Set")
        self.assertIsNone(sky["class"])
        self.assertEqual(sky["state"], "user")
        self.assertEqual(sky["help"], "Sky_Set(name, a|b) - picks the sky, (with brackets, and a comma)")

    def test_a_function_registered_once_per_platform_is_listed_once(self):
        found, _ = functions()
        self.assertEqual([entry["name"] for entry in found], ["GetArmy", "Sky_Set"])

    def test_a_constant_of_the_same_name_in_another_file_does_not_count(self):
        def file(name, help_name="kHelp"):
            return (
                'constexpr const char* kHelp = "%s:SetSpeed()";\n'
                'static CScrLuaBinder a(moho::SCR_SimLuaInitSet(), "SetSpeed", &cfunc_%s, nullptr, "%s", %s);\n'
            ) % (name, name, name, help_name)

        shared = 'constexpr const char* kShared = "%s";\n'
        files = [
            ("src/slide.cpp", file("Slide")),
            ("src/rotate.cpp", file("Rotate")),
            ("src/other.cpp", file("Other", "names::kShared")),
            ("src/z.h", shared % "of z"),
            ("src/b.h", shared % "of b"),
        ]
        # Whatever order the files come in: systems list folders differently.
        for given in (files, files[::-1]):
            found, _ = lua_api.extract(iter(given))
            self.assertEqual(
                {entry["class"]: entry["help"] for entry in found},
                {"Slide": "Slide:SetSpeed()", "Rotate": "Rotate:SetSpeed()", "Other": "of b"},
            )

    def test_a_name_that_cannot_be_read_is_reported(self):
        self.assertEqual(functions()[1], [("src/a.cpp", "kNowhere", '"<global>"')])


class Build(unittest.TestCase):
    def data(self, known=None, release=None):
        return lua_api.build(functions()[0], {"sim|Unit|GetArmy"}, known or {}, release)["functions"]

    def test_a_function_the_game_had_is_the_games_and_another_is_ours(self):
        unit, sky = self.data()
        self.assertEqual(unit["origin"], "game")
        self.assertNotIn("since", unit)
        self.assertEqual((sky["origin"], sky["since"]), ("scfa-re", "next release"))

    def test_a_release_stamps_what_was_unreleased_and_keeps_the_older_ones(self):
        self.assertEqual(self.data(release="2026.12.005")[1]["since"], "2026.12.005")
        known = {"user||Sky_Set": "2026.12.001"}
        self.assertEqual(self.data(known, "2026.12.005")[1]["since"], "2026.12.001")


class Pages(unittest.TestCase):
    def test_the_added_page_lists_only_ours_under_its_family_with_table_marks_escaped(self):
        data = lua_api.build(functions()[0], {"sim|Unit|GetArmy"}, {}, None)
        text = lua_api.render_added(data)
        self.assertIn("1 of the engine's 2 Lua functions", text)
        self.assertIn("### `Sky_` functions", text)
        self.assertIn(
            "| [`Sky_Set`](lua/Sky.md#sky_set) | Picks the sky, (with brackets, and a comma)"
            "<br><sub>Arguments: `name`, `a\\|b`</sub> "
            "| next release |",
            text,
        )
        self.assertNotIn("GetArmy", text.split("## Interface")[1])

    def test_a_state_page_lists_every_function_with_a_method_under_its_class(self):
        data = lua_api.build(functions()[0], {"sim|Unit|GetArmy"}, {}, None)
        text = lua_api.render_state(data, "sim")
        self.assertIn("## Unit", text)
        self.assertIn("| `Unit:GetArmy` | The unit's army, a \"number\"<br><sub>Returns: `army`</sub> |  |", text)

    def test_a_cell_keeps_a_table_whole(self):
        self.assertEqual(lua_api.cell("a|b <c>\n  d & e"), "a\\|b &lt;c&gt; d &amp; e")


def entry(help_text, name="Go", owner=None, state="user"):
    return {"state": state, "class": owner, "name": name, "help": help_text}


class HelpLines(unittest.TestCase):
    def test_a_call_gives_its_arguments_what_it_returns_and_the_text_after_it(self):
        found = lua_api.help_signature(entry("bool, why Go(path [, swaps]) - starts it.", "Go"))
        self.assertEqual(found["arguments"], [{"name": "path"}, {"name": "swaps", "optional": True}])
        self.assertEqual(found["returns"], [{"type": "bool"}, {"name": "why"}])
        self.assertEqual(found["text"], "starts it.")

    def test_an_argument_is_optional_from_its_bracket_on_and_self_is_not_one(self):
        found = lua_api.help_signature(entry("Control:Go(self, a, [b], c?, d|nil) -- text", "Go", "CMauiControl"))
        self.assertEqual(
            found["arguments"],
            [
                {"name": "a"},
                {"name": "b", "optional": True},
                {"name": "c", "optional": True},
                {"name": "d", "or_nil": True},
            ],
        )
        self.assertEqual(lua_api.help_arguments("a [, b [, c]]")[2], {"name": "c", "optional": True})

    def test_a_type_is_read_before_or_after_the_name(self):
        self.assertEqual(
            lua_api.help_arguments("string id, on: boolean, [size: number], bool, entity|nil"),
            [
                {"name": "id", "type": "string"},
                {"name": "on", "type": "boolean"},
                {"name": "size", "type": "number", "optional": True},
                {"type": "bool"},
                {"name": "entity", "or_nil": True},
            ],
        )

    def test_a_call_with_a_table_takes_one_table_with_those_fields(self):
        found = lua_api.help_signature(entry("number Go{page=, list=} - asks.", "Go"))
        self.assertEqual(found["arguments"], [{"name": "options", "type": "table", "fields": ["page", "list"]}])

    def test_a_result_named_before_an_equals_sign_is_a_return_value(self):
        self.assertEqual(lua_api.help_signature(entry("ok = Go(id)", "Go"))["returns"], [{"name": "ok"}])

    def test_a_help_that_is_a_sentence_is_no_call(self):
        self.assertIsNone(lua_api.help_signature(entry("Filter a list of units to those in Go (the category)", "Go")))
        self.assertIsNone(lua_api.help_signature(entry("Go", "Go")))


ANNOTATIONS = """---@meta

--- Restricts the army.
---@param army Army
---@param category? EntityCategory | string
---@param callback fun(ok: boolean, why: string)
---@return boolean ok # whether it did
---@return table<string, number>?
function Restrict(army, category, callback, loose)
end

---@return number
function CMauiText:GetScale()
end
"""


class Annotations(unittest.TestCase):
    def test_an_annotated_function_has_its_arguments_and_return_values_with_types(self):
        found = lua_api.annotated(ANNOTATIONS, "sim")["sim||Restrict"]
        self.assertEqual(
            found["arguments"],
            [
                {"name": "army", "type": "Army"},
                {"name": "category", "type": "EntityCategory | string", "optional": True},
                {"name": "callback", "type": "fun(ok: boolean, why: string)"},
                {"name": "loose"},
            ],
        )
        self.assertEqual(found["returns"], [{"type": "boolean", "name": "ok"}, {"type": "table<string, number>?"}])

    def test_a_method_is_filed_under_the_class_its_file_is_named_after(self):
        found = lua_api.annotated(ANNOTATIONS, "user", "CMauiText")
        self.assertEqual(found["user|CMauiText|GetScale"], {"arguments": [], "returns": [{"type": "number"}]})

    def test_the_annotation_wins_over_the_help_line_and_a_core_one_serves_both_states(self):
        signatures = {"core||Go": {"arguments": [{"name": "id", "type": "number"}], "returns": []}}
        found = lua_api.signature_of(entry("ok = Go(x)", "Go", state="sim"), signatures)
        self.assertEqual((found["from"], found["arguments"]), ("faf", [{"name": "id", "type": "number"}]))
        self.assertEqual(lua_api.signature_of(entry("ok = Go(x)", "Go"), {})["from"], "help")
        self.assertIsNone(lua_api.signature_of(entry("Does a thing", "Go"), {}))


class Cells(unittest.TestCase):
    def data(self, help_text, signatures=None):
        made = [{**entry(help_text), "function": "f", "file": "src/a.cpp"}]
        return lua_api.build(made, set(), {}, None, signatures)["functions"][0]

    def test_types_show_beside_the_names_and_a_bar_in_a_type_stays_in_the_cell(self):
        signatures = {
            "user||Go": {
                "arguments": [{"name": "mode", "type": "boolean | string"}, {"name": "n", "optional": True}],
                "returns": [{"type": "Unit[]", "name": "units"}],
            }
        }
        self.assertEqual(
            lua_api.what(self.data("Go(mode) - sets it", signatures)),
            "Sets it<br><sub>Arguments: `mode: boolean \\| string`, `n` (optional) · Returns: `units: Unit[]`</sub>",
        )

    def test_a_help_that_is_only_a_call_shows_the_call_s_parts_and_one_without_parts_says_so(self):
        self.assertEqual(lua_api.what(self.data("ok = Go(id)")), "Arguments: `id` · Returns: `ok`")
        self.assertEqual(lua_api.what(self.data("Go()")), "Takes no arguments")

    def test_a_help_that_is_no_call_stays_whole(self):
        self.assertEqual(lua_api.what(self.data("Go")), "Go")
        self.assertEqual(
            lua_api.what(self.data("the session's mode, who runs the links, and each link with its numbers")),
            "The session's mode, who runs the links, and each link with its numbers",
        )


class Details(unittest.TestCase):
    NOTES = MappingProxyType(
        {
            "user||Go": {
                "text": "Longer words.",
                "arguments": [
                    {"name": "id", "type": "number", "text": "which one"},
                    {"name": "how", "type": "string", "optional": True},
                ],
                "returns": [{"type": "boolean", "text": "whether it went"}, {"type": "string", "name": "why"}],
                "example": "local ok = Go(1)\n",
                "example_text": "Goes.",
                "warning": "Slow.",
            },
            "sim|Unit|Stop": {"changed": [{"since": "2026.12.004", "text": "Stops at once."}]},
        }
    )

    def data(self):
        made = [
            {**entry("ok = Go(id) - goes there"), "function": "f", "file": "src/a.cpp"},
            {**entry("Sky_Set(name)", "Sky_Set"), "function": "g", "file": "src/b.cpp"},
            {**entry("Unit:Stop()", "Stop", "Unit", "sim"), "function": "h", "file": "src/c.cpp"},
            {**entry("Unit:Walk()", "Walk", "Unit", "sim"), "function": "i", "file": "src/c.cpp"},
        ]
        return lua_api.build(made, {"sim|Unit|Stop", "sim|Unit|Walk"}, {}, None, {}, self.NOTES)

    def test_the_notes_give_a_function_its_arguments_and_the_rest(self):
        go = self.data()["functions"][0]
        self.assertEqual((go["name"], go["signature"], go["arguments"][0]["type"]), ("Go", "notes", "number"))
        self.assertEqual(lua_api.signature(go), "boolean, string Go( number id, [string how] )")
        self.assertEqual(lua_api.signature(self.data()["functions"][2]), "Unit:Stop()")

    def test_a_section_has_the_call_the_texts_the_lists_and_the_example(self):
        text = "\n".join(lua_api.detail(self.data()["functions"][0]))
        self.assertIn("## Go\n\n```lua\nboolean, string Go( number id, [string how] )\n```", text)
        self.assertIn("*Interface · next release · [source](../../../src/a.cpp)*", text.replace("since ", ""))
        self.assertIn("Goes there\n\nLonger words.\n\n> [!WARNING]\n> Slow.", text)
        self.assertIn("**Arguments**\n\n1. `number` **id**: which one\n2. `string` **how** (optional)", text)
        self.assertIn("**Returns**\n\n1. `boolean`: whether it went\n2. `string` **why**", text)
        self.assertIn("**Example**\n\nGoes.\n\n```lua\nlocal ok = Go(1)\n```", text)

    def test_added_and_changed_functions_get_pages_by_family_and_the_tables_link_them(self):
        data = self.data()
        pages = lua_api.render_details(data)
        self.assertEqual(sorted(pages), ["Sky.md", "Unit.md", "globals-interface.md"])
        self.assertIn("**Changed in 2026.12.004:** Stops at once.", pages["Unit.md"])
        self.assertNotIn("Walk", pages["Unit.md"])
        added = lua_api.render_added(data)
        self.assertIn("| [`Go`](lua/globals-interface.md#go) | Goes there", added)
        self.assertIn("| [`Unit:Stop`](lua/Unit.md#unitstop) | Stops at once. | 2026.12.004 |", added)
        self.assertIn("| `Unit:Walk` |", lua_api.render_state(data, "sim"))


class ReadFromTheCode(unittest.TestCase):
    BODY = """
  int NoteBody(lua_State* const L)
  {
    const std::string name = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    const int count = lua_isnumber(L, 2) ? static_cast<int>(lua_tonumber(L, 2)) : 0;
    if (lua_type(L, 3) == LUA_TTABLE || lua_toboolean(L, 3)) {
      return 0;
    }
    return 1;
  }
"""

    def test_a_body_says_what_each_place_on_the_stack_is(self):
        body = lua_api.body_of("int NoteBody(lua_State*);\n" + self.BODY, "NoteBody")
        self.assertEqual(lua_api.read_types(body), {1: "string", 2: "number", 3: "table | boolean"})
        self.assertIsNone(lua_api.body_of(self.BODY, "OtherBody"))
        self.assertEqual(lua_api.read_types(None), {})

    def test_an_added_function_gets_the_types_its_help_line_lacks(self):
        entry = {
            "state": "user",
            "class": None,
            "name": "Note",
            "help": "bool Note(name, count: integer) - notes it.",
            "function": "NoteBody",
            "file": "a.cpp",
            "reads": {1: "string", 2: "number"},
        }
        made = lua_api.build([entry], set(), {}, None)["functions"][0]
        self.assertEqual([item.get("type") for item in made["arguments"]], ["string", "integer"])
        method = dict(entry, **{"class": "Control", "reads": {2: "string"}})
        made = lua_api.build([method], set(), {}, None)["functions"][0]
        self.assertEqual(made["arguments"][0].get("type"), "string")
        game = lua_api.build([entry], {lua_api.key(entry)}, {}, None)["functions"][0]
        self.assertNotIn("type", game["arguments"][0])


if __name__ == "__main__":
    unittest.main()
