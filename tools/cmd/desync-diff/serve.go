// `desync-diff serve`: receives the desync dumps the engine uploads (telemetry_DumpEndpoint), keeps
// them per game, compares them once two armies' dumps are in, and serves them back.
//
// Each upload is one POST whose body is a .tar.gz and whose X-FAF-Dump header names it
// (desync_<game id>_<beat tag>_army<A>.tar.gz). It is checked as a dump (header.json in the
// archive), stored as <out>/<game id>/<name>, and answered 201. Once a game has dumps from two
// armies, they are compared and the report goes to <out>/<game id>/report.txt.
//
// A crash report (crash_....txt.gz) is stored the same way, and a player's bug report from the launcher
// (bug_....zip) under <out>/bugs/.
//
// Reading: GET <prefix>/ lists the games, <prefix>/<game id>/ a game's files, and
// <prefix>/<game id>/<file> downloads one (a dump or report.txt). With --read-token set, a read
// needs "Authorization: Bearer <read token>" or "?token=<read token>"; the upload token (which
// ships with the game) never reads. GET /healthz answers "ok" without a token.
//
// --token and --read-token default to the FAF_UPLOAD_TOKEN and FAF_READ_TOKEN environment
// variables. Plain HTTP: put TLS in front (tools/desync-server).
package main

import (
	"archive/tar"
	"archive/zip"
	"bytes"
	"compress/gzip"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"html"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

var (
	dumpName = regexp.MustCompile(`^desync_([A-Za-z0-9_.-]+?)_(beat\d+|at\d+)_army(-?\d+)\.tar\.gz$`)
	gameName = regexp.MustCompile(`^[A-Za-z0-9_.-]+$`)
	// A crash report the engine sends on the start after a crash (src/moho/sim/CrashUpload.h):
	// crash_<game id or "local">_<YYYYMMDD_HHMMSS>[_assert]_<8 hex>.txt.gz, the report's text gzip'd.
	crashName = regexp.MustCompile(`^crash_([A-Za-z0-9_.-]+?)_(\d{8}_\d{6})(_assert)?_([0-9a-f]{8})\.txt\.gz$`)
	// A player's bug report from the launcher (src/moho/app/BugReport.h): bug_<YYYYMMDD_HHMMSS>_<8 hex>.zip.
	bugName = regexp.MustCompile(`^bug_\d{8}_\d{6}_[0-9a-f]{8}\.zip$`)
)

// bugFolder holds the bug reports, which belong to no game.
const bugFolder = "bugs"

// maxBugsMB caps what the bug reports take together: the upload token ships with the game, and a full disk would stop
// the desync dumps too. The next report is refused then, and the player keeps the file.
const maxBugsMB = 2048

// bugsFull reports whether a report of `more` bytes would go past `limit` bytes in the folder.
func bugsFull(folder string, more, limit int64) bool {
	entries, _ := os.ReadDir(folder)
	for _, entry := range entries {
		if info, err := entry.Info(); err == nil {
			more += info.Size()
		}
	}
	return more > limit
}

// checkBug checks an uploaded bug report: a zip whose report.txt starts as the launcher's do, not a zip bomb.
func checkBug(data []byte) error {
	archive, err := zip.NewReader(bytes.NewReader(data), int64(len(data)))
	if err != nil {
		return fmt.Errorf("not a bug report: %v", err)
	}
	var unpacked uint64
	found := false
	for _, file := range archive.File {
		if file.UncompressedSize64 > maxUnpackedMB<<20 {
			return fmt.Errorf("not a bug report: unpacks to more than %d MB", maxUnpackedMB)
		}
		if unpacked += file.UncompressedSize64; unpacked > maxUnpackedMB<<20 {
			return fmt.Errorf("not a bug report: unpacks to more than %d MB", maxUnpackedMB)
		}
		if file.Name != "report.txt" {
			continue
		}
		reader, err := file.Open()
		if err != nil {
			return fmt.Errorf("not a bug report: %v", err)
		}
		head, err := io.ReadAll(io.LimitReader(reader, 64))
		reader.Close()
		if err != nil {
			return fmt.Errorf("not a bug report: %v", err)
		}
		found = strings.HasPrefix(string(head), "=== scfa-re bug report ===")
	}
	if !found {
		return errors.New("not a bug report: no report.txt with the report's title")
	}
	return nil
}

// maxCrashMB caps what one crash report may unpack to; real ones are a few hundred KB.
const maxCrashMB = 16

// checkCrash checks an uploaded crash report: gzip'd text that starts as the engine's reports do.
func checkCrash(data []byte) error {
	gz, err := gzip.NewReader(bytes.NewReader(data))
	if err != nil {
		return fmt.Errorf("not a crash report: %v", err)
	}
	text, err := io.ReadAll(io.LimitReader(gz, maxCrashMB<<20+1))
	if err != nil {
		return fmt.Errorf("not a crash report: %v", err)
	}
	if len(text) > maxCrashMB<<20 {
		return fmt.Errorf("not a crash report: unpacks to more than %d MB", maxCrashMB)
	}
	head := string(text[:min(len(text), 64)])
	if !strings.HasPrefix(head, "=== FAF crash report ===") && !strings.HasPrefix(head, "FAF crash report (POSIX)") {
		return errors.New("not a crash report: it doesn't start with the report's title")
	}
	return nil
}

// maxUnpackedMB caps what one dump may unpack to: a compare holds two dumps in memory, and the
// pod has 512 MB. Real dumps unpack to a few MB.
const maxUnpackedMB = 128

type options struct {
	host, prefix, out, token, readToken string
	port, maxMB                         int
}

type server struct {
	options
	compareLock sync.Mutex
}

func runServe(args []string) int {
	var o options
	flags := flag.NewFlagSet("desync-diff serve", flag.ContinueOnError)
	flags.StringVar(&o.host, "host", "127.0.0.1", "address to listen on")
	flags.IntVar(&o.port, "port", 4319, "port")
	flags.StringVar(&o.prefix, "prefix", "/dumps", "path the dumps are read under")
	flags.StringVar(&o.out, "out", "received-dumps", "storage folder")
	flags.StringVar(&o.token, "token", os.Getenv("FAF_UPLOAD_TOKEN"), "upload token (default $FAF_UPLOAD_TOKEN)")
	flags.StringVar(&o.readToken, "read-token", os.Getenv("FAF_READ_TOKEN"), "read token (default $FAF_READ_TOKEN)")
	flags.IntVar(&o.maxMB, "max-mb", 64, "largest body accepted, in MB")
	if err := flags.Parse(args); err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return 0
		}
		return 2
	}
	o.prefix = "/" + strings.Trim(o.prefix, "/")
	log.SetFlags(0)
	s := &server{options: o}
	address := net.JoinHostPort(o.host, strconv.Itoa(o.port))
	httpServer := &http.Server{
		Addr:              address,
		Handler:           s,
		ReadHeaderTimeout: 30 * time.Second,
		ReadTimeout:       10 * time.Minute,
		WriteTimeout:      10 * time.Minute,
		IdleTimeout:       2 * time.Minute,
	}
	out, _ := filepath.Abs(o.out)
	log.Printf("receiving dumps on http://%s:%d%s, storing under %s", o.host, o.port, o.prefix, out)
	log.Print(httpServer.ListenAndServe())
	return 1
}

// checkDump reads header.json from an uploaded .tar.gz and checks it is a dump of a known
// format whose files unpack to at most maxUnpackedMB.
func checkDump(data []byte) (map[string]any, error) {
	fail := func(err error) (map[string]any, error) { return nil, fmt.Errorf("not a desync dump: %v", err) }
	gz, err := gzip.NewReader(bytes.NewReader(data))
	if err != nil {
		return fail(err)
	}
	reader := tar.NewReader(gz)
	var raw []byte
	var unpacked int64
	for {
		member, err := reader.Next()
		if err == io.EOF {
			break
		}
		if err != nil {
			return fail(err)
		}
		unpacked += member.Size
		if unpacked > maxUnpackedMB<<20 {
			return fail(fmt.Errorf("unpacks to more than %d MB", maxUnpackedMB))
		}
		if member.Name == "header.json" {
			if raw, err = io.ReadAll(reader); err != nil {
				return fail(err)
			}
		}
	}
	if raw == nil {
		return fail(errors.New("no header.json in the archive"))
	}
	value, err := decodeJSON(raw)
	if err != nil {
		return fail(err)
	}
	header, ok := value.(map[string]any)
	if !ok {
		return fail(errors.New("header.json is not an object"))
	}
	if format := header["format"]; !pyEqual(format, json.Number("1")) {
		return nil, fmt.Errorf("unknown dump format %s", pyReprValue(format))
	}
	return header, nil
}

// compareGame writes <folder>/report.txt once the folder has dumps from two armies or more.
func compareGame(folder string) (string, int, bool) {
	entries, err := os.ReadDir(folder)
	if err != nil {
		return "", 0, false
	}
	var dumps []string
	armies := map[string]bool{}
	for _, entry := range entries {
		if m := dumpName.FindStringSubmatch(entry.Name()); m != nil {
			dumps = append(dumps, filepath.Join(folder, entry.Name()))
			armies[m[3]] = true
		}
	}
	if len(armies) < 2 {
		return "", 0, false
	}
	sort.Strings(dumps)
	text, code := compareDumps(dumps, readLimited, 10, 20, false)
	report := filepath.Join(folder, "report.txt")
	if err := writeReplace(report, []byte(text)); err != nil {
		log.Printf("writing %s: %v", report, err)
	}
	return report, code, true
}

// readLimited reads a stored dump, refusing one that unpacks to more than maxUnpackedMB.
func readLimited(path string) ([]byte, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	if strings.HasSuffix(strings.ToLower(path), ".tar.gz") {
		if _, err := checkDump(data); err != nil {
			return nil, err
		}
	}
	return data, nil
}

func writeReplace(path string, data []byte) error {
	if err := os.WriteFile(path+".tmp", data, 0o644); err != nil {
		return err
	}
	return os.Rename(path+".tmp", path)
}

func (s *server) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	switch r.Method {
	case http.MethodPost:
		s.upload(w, r)
	case http.MethodGet:
		s.read(w, r)
	default:
		reply(w, http.StatusNotImplemented, "unsupported method "+pyRepr(r.Method))
	}
}

func (s *server) upload(w http.ResponseWriter, r *http.Request) {
	if s.token != "" && r.Header.Get("Authorization") != "Bearer "+s.token {
		reply(w, http.StatusUnauthorized, "bad token")
		return
	}
	name := r.Header.Get("X-FAF-Dump")
	match := dumpName.FindStringSubmatch(name)
	crash := crashName.FindStringSubmatch(name)
	bug := bugName.MatchString(name)
	if match == nil && crash == nil && !bug {
		reply(w, http.StatusBadRequest, "X-FAF-Dump is not a dump name: "+pyRepr(name))
		return
	}
	// "." and ".." fit the name pattern but would put the file beside or above the storage folder.
	if game := append(append(match, crash...), "", "")[1]; game == "." || game == ".." {
		reply(w, http.StatusBadRequest, "X-FAF-Dump names no game: "+pyRepr(name))
		return
	}
	length := max(r.ContentLength, 0)
	if length <= 0 || length > int64(s.maxMB)<<20 {
		reply(w, http.StatusRequestEntityTooLarge, fmt.Sprintf("body of %d bytes", length))
		return
	}
	data := make([]byte, length)
	if _, err := io.ReadFull(r.Body, data); err != nil {
		reply(w, http.StatusBadRequest, fmt.Sprintf("body shorter than %d bytes: %v", length, err))
		return
	}
	if crash != nil {
		s.storeReport(w, "crash", name, crash[1], data, checkCrash)
		return
	}
	if bug {
		if bugsFull(filepath.Join(s.out, bugFolder), length, maxBugsMB<<20) {
			reply(w, http.StatusInsufficientStorage, "no room for bug reports")
			log.Printf("bug report %s refused: the folder %s holds %d MB, delete what was read", name, bugFolder, maxBugsMB)
			return
		}
		s.storeReport(w, "bug", name, bugFolder, data, checkBug)
		return
	}
	header, err := checkDump(data)
	if err != nil {
		reply(w, http.StatusBadRequest, err.Error())
		return
	}
	game := match[1]
	folder := filepath.Join(s.out, game)
	path := filepath.Join(folder, name)
	err = os.MkdirAll(folder, 0o755)
	if err == nil {
		err = writeReplace(path, data)
	}
	if err != nil {
		reply(w, http.StatusInternalServerError, "storing failed")
		log.Printf("storing %s: %v", path, err)
		return
	}
	build, _ := header["build"].(map[string]any)
	log.Printf("stored %s (%d bytes, build %s, local army %s)", path, len(data), pyStr(build["commit"]), pyStr(header["local_army"]))
	s.compareLock.Lock()
	report, code, compared := compareGame(folder)
	s.compareLock.Unlock()
	if compared {
		log.Printf("compared %s: exit %d (0 same, 1 differ, 2 invalid input)", report, code)
	}
	body := fmt.Sprintf(`{"stored": %s, "url": %s}`, pyJSONString(name), pyJSONString(s.prefix+"/"+game+"/"+name))
	replyKind(w, http.StatusCreated, body, "application/json")
}

// storeReport keeps a crash or bug report as <out>/<game>/<name>, a crash beside the game's desync dumps; no compare.
func (s *server) storeReport(w http.ResponseWriter, kind, name, game string, data []byte, check func([]byte) error) {
	if err := check(data); err != nil {
		reply(w, http.StatusBadRequest, err.Error())
		return
	}
	folder := filepath.Join(s.out, game)
	path := filepath.Join(folder, name)
	err := os.MkdirAll(folder, 0o755)
	if err == nil {
		err = writeReplace(path, data)
	}
	if err != nil {
		reply(w, http.StatusInternalServerError, "storing failed")
		log.Printf("storing %s: %v", path, err)
		return
	}
	log.Printf("stored %s report %s (%d bytes)", kind, path, len(data))
	body := fmt.Sprintf(`{"stored": %s, "url": %s}`, pyJSONString(name), pyJSONString(s.prefix+"/"+game+"/"+name))
	replyKind(w, http.StatusCreated, body, "application/json")
}

func (s *server) read(w http.ResponseWriter, r *http.Request) {
	path := r.URL.EscapedPath()
	if path == "/healthz" {
		reply(w, http.StatusOK, "ok")
		return
	}
	token := r.URL.Query().Get("token")
	if s.readToken != "" && r.Header.Get("Authorization") != "Bearer "+s.readToken && token != s.readToken {
		reply(w, http.StatusUnauthorized, "bad read token")
		return
	}
	prefix := strings.TrimRight(s.prefix, "/")
	if !(path == prefix || strings.HasPrefix(path, prefix+"/")) {
		reply(w, http.StatusNotFound, "not found")
		return
	}
	var parts []string
	for _, part := range strings.Split(path[len(prefix):], "/") {
		if part != "" {
			parts = append(parts, part)
		}
	}
	suffix := ""
	if token != "" {
		suffix = "?token=" + pyQuote(token)
	}
	if len(parts) == 0 {
		var games []string
		if entries, err := os.ReadDir(s.out); err == nil {
			for _, entry := range entries {
				if entry.IsDir() && gameName.MatchString(entry.Name()) {
					games = append(games, entry.Name())
				}
			}
		}
		sort.Sort(sort.Reverse(sort.StringSlice(games)))
		var rows strings.Builder
		for _, game := range games {
			entries, _ := os.ReadDir(filepath.Join(s.out, game))
			dumps, crashes, bugs, report := 0, 0, 0, false
			for _, entry := range entries {
				if dumpName.MatchString(entry.Name()) {
					dumps++
				}
				if crashName.MatchString(entry.Name()) {
					crashes++
				}
				if bugName.MatchString(entry.Name()) {
					bugs++
				}
				report = report || entry.Name() == "report.txt"
			}
			if bugs > 0 {
				fmt.Fprintf(&rows, `<li><a href="%s/%s/%s">%s</a>: %d bug report(s)</li>`, prefix, game, suffix, html.EscapeString(game), bugs)
				continue
			}
			link := ""
			if report {
				link = fmt.Sprintf(`, <a href="%s/%s/report.txt%s">report</a>`, prefix, game, suffix)
			}
			fmt.Fprintf(&rows, `<li><a href="%s/%s/%s">%s</a>: %d dump(s), %d crash report(s)%s</li>`, prefix, game, suffix, html.EscapeString(game), dumps, crashes, link)
		}
		content := "<p>No dumps yet.</p>"
		if rows.Len() > 0 {
			content = "<ul>" + rows.String() + "</ul>"
		}
		page(w, "Desync dumps", content)
		return
	}
	game := parts[0]
	folder := filepath.Join(s.out, game)
	if info, err := os.Stat(folder); !gameName.MatchString(game) || game == "." || game == ".." || err != nil || !info.IsDir() || len(parts) > 2 {
		reply(w, http.StatusNotFound, "not found")
		return
	}
	if len(parts) == 1 {
		entries, _ := os.ReadDir(folder)
		var names []string
		for _, entry := range entries {
			if storedName(entry.Name()) {
				names = append(names, entry.Name())
			}
		}
		sort.Strings(names)
		var rows strings.Builder
		for _, name := range names {
			var size int64
			if info, err := os.Stat(filepath.Join(folder, name)); err == nil {
				size = info.Size()
			}
			fmt.Fprintf(&rows, `<li><a href="%s/%s/%s%s">%s</a> (%d bytes)</li>`, prefix, game, name, suffix, html.EscapeString(name), size)
		}
		page(w, "Game "+game, "<ul>"+rows.String()+"</ul>")
		return
	}
	name := parts[1]
	file := filepath.Join(folder, name)
	info, err := os.Stat(file)
	if !storedName(name) || err != nil || !info.Mode().IsRegular() {
		reply(w, http.StatusNotFound, "not found")
		return
	}
	body, err := os.ReadFile(file)
	if err != nil {
		reply(w, http.StatusNotFound, "not found")
		return
	}
	kind := "application/gzip"
	if bugName.MatchString(name) {
		kind = "application/zip"
	}
	if name == "report.txt" {
		kind = "text/plain; charset=utf-8"
	} else {
		w.Header().Set("Content-Disposition", fmt.Sprintf(`attachment; filename="%s"`, name))
	}
	w.Header().Set("Content-Type", kind)
	w.Header().Set("Content-Length", strconv.Itoa(len(body)))
	w.WriteHeader(http.StatusOK)
	w.Write(body)
}

// storedName says whether a folder's file is one the server keeps: a dump, a crash or bug report, or the compare's report.
func storedName(name string) bool {
	return dumpName.MatchString(name) || crashName.MatchString(name) || bugName.MatchString(name) || name == "report.txt"
}

func page(w http.ResponseWriter, title, content string) {
	t := html.EscapeString(title)
	replyKind(w, http.StatusOK, "<!doctype html><meta charset=utf-8><title>"+t+"</title><h1>"+t+"</h1>"+content, "text/html; charset=utf-8")
}

func reply(w http.ResponseWriter, code int, text string) {
	replyKind(w, code, text, "text/plain; charset=utf-8")
}

func replyKind(w http.ResponseWriter, code int, text, kind string) {
	w.Header().Set("Content-Type", kind)
	w.Header().Set("Content-Length", strconv.Itoa(len(text)))
	w.WriteHeader(code)
	io.WriteString(w, text)
	if code >= 400 {
		log.Printf("refused %d: %s", code, text)
	}
}
