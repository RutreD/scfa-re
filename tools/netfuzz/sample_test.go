package netfuzz

import (
	"bytes"
	"encoding/hex"
	"os"
	"strconv"
	"strings"
	"testing"
)

// samplePackets are the packets that the engine's own test reads too (tests/samples/README.md), by type.
func samplePackets(t *testing.T) map[string]map[string]string {
	t.Helper()
	data, err := os.ReadFile("../../tests/samples/net-packets.txt")
	if err != nil {
		t.Fatal(err)
	}
	packets := map[string]map[string]string{}
	for _, line := range strings.Split(string(data), "\n") {
		if strings.HasPrefix(line, "#") || strings.TrimSpace(line) == "" {
			continue
		}
		row := map[string]string{}
		for _, word := range strings.Fields(line) {
			key, value, _ := strings.Cut(word, "=")
			row[key] = value
		}
		packets[row["type"]] = row
	}
	return packets
}

func TestPacketsAreTheEnginesSample(t *testing.T) {
	number := func(row map[string]string, key string, bits int) uint64 {
		t.Helper()
		n, err := strconv.ParseUint(row[key], 10, bits)
		if err != nil {
			t.Fatalf("%s: %s: %v", row["type"], key, err)
		}
		return n
	}
	raw := func(row map[string]string, key string) []byte {
		t.Helper()
		b, err := hex.DecodeString(row[key])
		if err != nil || row[key] == "" {
			t.Fatalf("%s: %s %q: %v", row["type"], key, row[key], err)
		}
		return b
	}
	packets := samplePackets(t)
	types := map[string]byte{"PT_Connect": PTConnect, "PT_Answer": PTAnswer, "PT_Data": PTData, "PT_Ack": PTAck,
		"PT_KeepAlive": PTKeepAlive, "PT_Goodbye": PTGoodbye, "PT_NATTraversal": PTNATTraversal}
	if len(packets) != len(types) {
		t.Fatalf("%d packets, want %d", len(packets), len(types))
	}
	for name, kind := range types {
		row, ok := packets[name]
		if !ok {
			t.Errorf("no sample of %s", name)
			continue
		}
		if n := number(row, "number", 8); n != uint64(kind) {
			t.Errorf("%s is %d, want %d", name, kind, n)
		}
		want := raw(row, "bytes")
		if kind == PTNATTraversal { // no header: the marker, then the message
			if got := append([]byte{kind}, raw(row, "message")...); !bytes.Equal(got, want) {
				t.Errorf("%s: %x, want %x", name, got, want)
			}
			continue
		}
		var body []byte
		switch kind {
		case PTConnect:
			body = ConnectBody(int32(number(row, "protocol", 31)), int64(number(row, "time", 63)),
				byte(number(row, "compression", 8)), raw(row, "sender"))
		case PTAnswer:
			body = AnswerBody(int32(number(row, "protocol", 31)), int64(number(row, "time", 63)),
				byte(number(row, "compression", 8)), raw(row, "sender"), raw(row, "receiver"))
		case PTData:
			body = raw(row, "data")
		}
		if n := number(row, "length", 16); n != uint64(len(body)) {
			t.Errorf("%s: a body of %d bytes, want %d", name, len(body), n)
		}
		header := Header{Type: kind, EarlyMask: uint32(number(row, "early", 32)), Serial: uint16(number(row, "serial", 16)),
			InResponseTo: uint16(number(row, "response", 16)), Sequence: uint16(number(row, "sequence", 16)),
			ExpectedSequence: uint16(number(row, "expected", 16))}
		if got := FrameHonest(header, body); !bytes.Equal(got, want) {
			t.Errorf("%s: %x, want %x", name, got, want)
		}
	}
	for _, name := range []string{"PT_Connect", "PT_Answer"} {
		if packets[name]["protocol"] != strconv.Itoa(ProtoUDP) {
			t.Errorf("%s: protocol %s, want %d", name, packets[name]["protocol"], ProtoUDP)
		}
	}
}

// The packets the generator means to be whole have the sample's type and size.
func TestGeneratedPacketsHaveTheSamplesForm(t *testing.T) {
	packets := samplePackets(t)
	generated, err := Generate(GenOptions{Seed: 1, Categories: []string{"connect", "answer", "data", "ack", "nat"}})
	if err != nil {
		t.Fatal(err)
	}
	byName := map[string][]byte{}
	for _, p := range generated {
		byName[p.Category+"/"+p.Name] = p.Data
	}
	for name, sample := range map[string]string{
		"connect/valid":                 "PT_Connect",
		"answer/valid-shape-rand-nonce": "PT_Answer",
		"data/seq-1-exp-0":              "PT_Data",
		"ack/ack-exp-1":                 "PT_Ack",
		"ack/keepalive-exp-1":           "PT_KeepAlive",
		"ack/goodbye-exp-1":             "PT_Goodbye",
		"nat/size-15":                   "PT_NATTraversal",
	} {
		got := byName[name]
		want, _ := hex.DecodeString(packets[sample]["bytes"])
		if len(got) == 0 || len(want) == 0 {
			t.Errorf("%s: %d bytes generated, %d in the sample", name, len(got), len(want))
			continue
		}
		if got[0] != want[0] {
			t.Errorf("%s: type %d, want %d", name, got[0], want[0])
		}
		if sample != "PT_Data" && sample != "PT_NATTraversal" && len(got) != len(want) {
			t.Errorf("%s: %d bytes, want %d", name, len(got), len(want))
		}
	}
}
