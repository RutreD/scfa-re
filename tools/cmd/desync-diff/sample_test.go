package main

import (
	"os"
	"reflect"
	"strings"
	"testing"
)

// The dump that the engine's own test writes too (tests/samples/README.md), in both of its forms.
func TestReadsTheEnginesSample(t *testing.T) {
	const agreed, ours, theirs = "0123456789abcdef0123456789abcdef", "11111111111111111111111111111111",
		"22222222222222222222222222222222"
	names := []string{"desync-dump.zip", "desync-dump.tar.gz"}
	read := func(name string) ([]byte, error) { return os.ReadFile("../../../tests/samples/" + name) }
	for _, name := range names {
		data, err := read(name)
		if err != nil {
			t.Fatal(err)
		}
		d, err := openDump(name, data)
		if err != nil {
			t.Fatal(err)
		}
		rows, err := d.hashRows()
		if err != nil {
			t.Fatalf("%s: %v", name, err)
		}
		want := []hashRow{{"250", "0", "Alpha", agreed, agreed}, {"250", "1", `Beta  "B"`, agreed, agreed},
			{"300", "0", "Alpha", ours, ours}, {"300", "1", `Beta  "B"`, theirs, ours}}
		if !reflect.DeepEqual(rows, want) {
			t.Errorf("%s: hashes %q, want %q", name, rows, want)
		}
		for _, field := range headerFields {
			if field[1] != "sse2" && d.get(field[0], field[1]) == nil { // no build of today writes that one
				t.Errorf("%s: header.json has no %s.%s", name, field[0], field[1])
			}
		}
		for _, field := range [][2]string{{"build", "identity"}, {"game", "replay"}, {"game", "faf_game_id"},
			{"desync", "dump_beat"}, {"desync", "first_mismatched_beat"}} {
			if d.get(field[0], field[1]) == nil {
				t.Errorf("%s: header.json has no %s.%s", name, field[0], field[1])
			}
		}
		if _, ok := d.header["local_army"]; !ok {
			t.Errorf("%s: header.json has no local_army", name)
		}
		if want := map[string]string{"ren_VSync": "1", "sim_DesyncDump": "-1"}; !reflect.DeepEqual(d.switches(), want) {
			t.Errorf("%s: switches %v, want %v", name, d.switches(), want)
		}
		if !reflect.DeepEqual(d.beats, []int{0, 300}) || len(d.beatLog(300)) != 4 {
			t.Errorf("%s: beats %v, %d lines of beat 300", name, d.beats, len(d.beatLog(300)))
		}
		if !reflect.DeepEqual(d.sources, map[int]string{0: "Alpha", 1: `Beta, "B"`}) || d.armies[1]["army"] != "ARMY_2" ||
			d.armies[1]["player"] != `Beta, "B"` {
			t.Errorf("%s: sources %v, armies %v", name, d.sources, d.armies)
		}
		if blueprint, army, ok := d.entityInfo("00000000"); !ok || blueprint != "uel0001" || army != 0 {
			t.Errorf("%s: state.txt gives entity 0 as %q of army %d", name, blueprint, army)
		}
	}
	if text, code := compareDumps(names, read, 10, 20, false); code != 0 || !strings.Contains(text, "no difference") {
		t.Errorf("the two forms compared: exit %d\n%s", code, text)
	}
}
