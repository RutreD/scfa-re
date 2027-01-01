package seat

import (
	"slices"
	"testing"
)

// A test game leaves the player's Steam alone, and takes the stand-in a run names.
func TestSteamOnlyWithAStandIn(t *testing.T) {
	c := Config{UID: 1, Init: "init.lua"}
	t.Setenv("SCFA_STEAM_CLIENT_LIBRARY", "")
	if !slices.Contains(c.GameArgs(1), "/nosteam") {
		t.Error("a test game without a stand-in may use the player's Steam")
	}
	t.Setenv("SCFA_STEAM_CLIENT_LIBRARY", "fake.dll")
	if slices.Contains(c.GameArgs(1), "/nosteam") {
		t.Error("the stand-in is turned off")
	}
}
