// Package fault has one mistake for each linter, which lint_test.go expects to be found. `./...` leaves testdata out.
package fault

import (
	"fmt"
	"time"
)

// Wrong prints a text as a number (go vet), and waits 5 ns (staticcheck).
func Wrong() {
	fmt.Printf("%d\n", "text")
	time.Sleep(5)
}
