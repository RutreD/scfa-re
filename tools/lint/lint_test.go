// Package lint tests that the linters of the Go programs look: a setting that switches a check off, or a version that
// drops it, would leave their steps in the workflow green.
package lint

import (
	"os/exec"
	"strings"
	"testing"
)

func TestEachLinterFindsAPlantedFault(t *testing.T) {
	for _, each := range []struct {
		finding string
		command []string
	}{
		{"wrong type string", []string{"vet", "./testdata/fault"}},
		{"SA1004", []string{"tool", "staticcheck", "./testdata/fault"}},
	} {
		out, err := exec.Command("go", each.command...).CombinedOutput()
		if err == nil || !strings.Contains(string(out), each.finding) {
			t.Errorf("go %s did not report %q (%v):\n%s", strings.Join(each.command, " "), each.finding, err, out)
		}
	}
}
