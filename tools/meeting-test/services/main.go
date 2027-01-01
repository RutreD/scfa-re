// Command services runs what tools/meeting-test/run.sh needs on its simulated internet beside the control service: a
// sign-in provider with two players (their access tokens go to files), the control service's configuration, and STUN
// servers. For that test only: it asks for no password.
//
//	services <folder> <host the control service listens on> <STUN address:port>...
package main

import (
	"encoding/binary"
	"log"
	"net"
	"net/http"
	"net/netip"
	"os"
	"path/filepath"
	"time"

	"faf-main/tools/oidcmock"
)

const provider = "127.0.0.1:27199"

func main() {
	if len(os.Args) < 4 {
		log.Fatal("usage: services <folder> <host> <STUN address:port>...")
	}
	folder, host := os.Args[1], os.Args[2]
	users := []oidcmock.User{{ID: 1001, Name: "Ann"}, {ID: 1002, Name: "Bo"}}
	idp, err := oidcmock.New("http://"+provider, "faf-control", "", []string{"http://" + host + ":27190/auth/callback"}, users...)
	if err != nil {
		log.Fatal(err)
	}
	for _, user := range users {
		write(filepath.Join(folder, user.Name+".token"), idp.AccessToken(user, []string{"lobby"}, time.Hour))
	}
	write(filepath.Join(folder, "control.yaml"), "listen: 0.0.0.0:27190\npublic_url: http://"+host+":27190\n"+
		"faf_api: http://127.0.0.1:9\n"+ // nothing there: these players have no FAF profile
		"oidc:\n  issuer: http://"+provider+"\n  client_id: faf-control\n  accept_access_tokens: true\n  required_scope: lobby\n"+
		"registration:\n  heartbeat_seconds: 15\n  player_games: true\n")
	for _, address := range os.Args[3:] {
		conn, err := net.ListenPacket("udp", address)
		if err != nil {
			log.Fatal(err)
		}
		go stun(conn.(*net.UDPConn))
	}
	log.Fatal(http.ListenAndServe(provider, idp))
}

func write(path, text string) {
	if err := os.WriteFile(path, []byte(text), 0o600); err != nil {
		log.Fatal(err)
	}
}

// stun answers Binding Requests (RFC 8489) with the address they came from.
func stun(conn *net.UDPConn) {
	const cookie = 0x2112A442
	buffer := make([]byte, 1500)
	for {
		n, from, err := conn.ReadFromUDPAddrPort(buffer)
		if err != nil {
			log.Fatal(err)
		}
		if n < 20 || binary.BigEndian.Uint16(buffer) != 1 || binary.BigEndian.Uint32(buffer[4:]) != cookie {
			continue
		}
		at := netip.AddrPortFrom(from.Addr().Unmap(), from.Port())
		address, family := at.Addr().AsSlice(), byte(1)
		if at.Addr().Is6() {
			family = 2
		}
		for i := range address {
			address[i] ^= buffer[4+i] // the cookie, then the transaction id
		}
		answer := binary.BigEndian.AppendUint16(nil, 0x0101)
		answer = binary.BigEndian.AppendUint16(answer, uint16(8+len(address)))
		answer = append(answer, buffer[4:20]...)
		answer = binary.BigEndian.AppendUint16(answer, 0x0020)
		answer = binary.BigEndian.AppendUint16(answer, uint16(4+len(address)))
		answer = append(answer, 0, family)
		answer = binary.BigEndian.AppendUint16(answer, at.Port()^(cookie>>16))
		answer = append(answer, address...)
		_, _ = conn.WriteToUDPAddrPort(answer, from)
	}
}
