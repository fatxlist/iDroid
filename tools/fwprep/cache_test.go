// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"maps"
	"os"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"testing"
)

// Encodings from the assembler (clang -arch arm64e).
var pauthCases = []struct {
	name     string
	in, want uint32
}{
	{"retab", 0xD65F0FFF, 0xD65F03C0},
	{"retaa", 0xD65F0BFF, 0xD65F03C0},
	{"braa x9, x13 -> br x9", 0xD71F092D, 0xD61F0120},
	{"blrab x1, x2 -> blr x1", 0xD73F0C22, 0xD63F0020},
	{"braaz x3 -> br x3", 0xD61F087F, 0xD61F0060},
	{"blrabz x4 -> blr x4", 0xD63F0C9F, 0xD63F0080},
	{"pacia x9, x13", 0xDAC101A9, insnNop},
	{"autdb x1, x2", 0xDAC11C41, insnNop},
	{"paciza x5", 0xDAC123E5, insnNop},
	{"autdzb x6", 0xDAC13FE6, insnNop},
	{"ldraa x0, [x1, #8] -> ldr", 0xF8201420, 0xF9400420},
	{"ldrab x2, [sp, #4088] -> ldr", 0xF8BFF7E2, 0xF947FFE2},
	{"ldraa x0, [x1, #-8] -> ldur", 0xF87FF420, 0xF85F8020},
	{"ldrab x0, [sp, #-256] -> ldur", 0xF8FE07E0, 0xF85003E0},
	{"ldraa x0, [x1, #-264]: no LDR takes it", 0xF87DF420, 0},
	{"ldraa x0, [x1, #-4096]: no LDR takes it", 0xF8600420, 0},
	{"ldraa x0, [x1, #8]! -> ldr pre-index", 0xF8201C20, 0xF8408C20},
	{"ldraa x0, [x1, #-256]! -> ldr pre-index", 0xF87E0C20, 0xF8500C20},
	{"ldraa x0, [x1, #248]! -> ldr pre-index", 0xF821FC20, 0xF84F8C20},
	{"ldraa x0, [x1, #256]!: no LDR takes it", 0xF8220C20, 0},
	{"xpacd x17", 0xDAC147F1, insnNop},
	{"xpaci x0: left ", 0xDAC143E0, 0},
	{"pacga x0, x1, x2: left ", 0x9AC23020, 0},
	{"fjcvtzs w0, d1: left", 0x1E7E0020, 0},
	{"pacibsp: a hint, left", 0xD503237F, 0},
	{"ret", 0xD65F03C0, 0},
}

func TestPlainPauth(t *testing.T) {
	for _, c := range pauthCases {
		if got := plainPauth(c.in); got != c.want {
			t.Errorf("%s: %#08x -> %#08x, want %#08x", c.name, c.in, got, c.want)
		}
	}
}

// One image in an executable mapping, named name (LC_ID_DYLIB): a retab and a pacia in its
// __text, data that looks like a pacia in its __const.
func pauthImage(name string) ([]byte, mapping) {
	const base, foff = 0x180000000, 0x4000
	b := make([]byte, foff+0x3000)
	put := func(off uint64, v uint32) { binary.LittleEndian.PutUint32(b[off:], v) }
	put64 := func(off uint64, v uint64) { binary.LittleEndian.PutUint64(b[off:], v) }
	const segSize, idSize = 72 + 2*80, 24 + 64
	h := uint64(foff)
	put(h, machMagic64)
	put(h+4, cpuTypeArm64)
	put(h+16, 2) // ncmds
	put(h+20, segSize+idSize)
	lc := h + 32
	put(lc, lcSegment64)
	put(lc+4, segSize)
	copy(b[lc+8:], "__TEXT")
	put(lc+64, 2) // nsects
	sect := func(s uint64, name string, addr, size uint64, flags uint32) {
		copy(b[s:], name)
		copy(b[s+16:], "__TEXT")
		put64(s+32, addr)
		put64(s+40, size)
		put(s+64, flags)
	}
	sect(lc+72, "__text", base+0x1000, 8, sectInstrPure|sectInstrSome)
	sect(lc+152, "__const", base+0x2000, 4, 0)
	id := lc + segSize
	put(id, lcIDDylib)
	put(id+4, idSize)
	put(id+8, 24) // the name's offset
	copy(b[id+24:], name)
	put(foff+0x1000, 0xD65F0FFF) // retab
	put(foff+0x1004, 0xDAC101A9) // pacia
	put(foff+0x2000, 0xDAC101A9) // data that looks like pacia
	return b, mapping{addr: base, size: 0x3000, foff: foff, initp: 5}
}

func words(b []byte, offs ...uint64) []uint32 {
	var out []uint32
	for _, o := range offs {
		out = append(out, binary.LittleEndian.Uint32(b[o:]))
	}
	return out
}

func TestRewritePauthSections(t *testing.T) {
	b, m := pauthImage("/usr/lib/libobjc.A.dylib")
	if n := rewriteCode(b, m, Options{}); n != 2 {
		t.Fatalf("rewrote %d, want 2", n)
	}
	got := words(b, m.foff+0x1000, m.foff+0x1004, m.foff+0x2000)
	if want := []uint32{insnRet, insnNop, 0xDAC101A9}; !slices.Equal(got, want) {
		t.Errorf("got %#08x, want %#08x", got, want)
	}
	if n := rewriteCode(b, m, Options{}); n != 0 {
		t.Errorf("second pass rewrote %d", n)
	}
}

// A mapping with no image holds the cache's stubs: only a stub's own branch changes.
func TestRewritePauthKeepsCorecrypto(t *testing.T) {
	b, m := pauthImage("/usr/lib/system/libcorecrypto.dylib")
	if n := rewriteCode(b, m, Options{Ldar: true}); n != 0 {
		t.Errorf("rewrote %d in corecrypto, whose FIPS self-test hashes its code", n)
	}
}

// A cache file's header fields are the file's: a mapping table, a mapping or a
// rebase chain past its end is an error naming the file, not a slice-bounds panic
// (or a silently accepted mapping).
func TestMalformedCacheHeader(t *testing.T) {
	build := func(mutate func(b []byte)) []byte {
		b := make([]byte, 0x200)
		copy(b, "dyld_v1  arm64e")
		mutate(b)
		return b
	}
	for _, tc := range []struct {
		name   string
		mutate func(b []byte)
	}{
		{"slide mapping table", func(b []byte) {
			le.PutUint32(b[0x138:], 0x10000)
			le.PutUint32(b[0x13c:], 1)
		}},
		{"plain mapping table", func(b []byte) {
			le.PutUint32(b[0x10:], 0x10000)
			le.PutUint32(b[0x14:], 1)
		}},
		{"mapping out of the file", func(b []byte) {
			le.PutUint32(b[0x10:], 0x40)
			le.PutUint32(b[0x14:], 1)
			le.PutUint64(b[0x40+8:], 0x1000)  // size
			le.PutUint64(b[0x40+16:], 0x1000) // file offset
		}},
		{"slide info out of the file", func(b []byte) {
			le.PutUint32(b[0x138:], 0x40)
			le.PutUint32(b[0x13c:], 1)
			le.PutUint64(b[0x40+24:], 0x2000) // slide info offset
			le.PutUint64(b[0x40+32:], 0x100)  // slide info size
		}},
		{"rebase chain out of the file", func(b []byte) {
			le.PutUint32(b[0x138:], 0x80)
			le.PutUint32(b[0x13c:], 1)
			le.PutUint64(b[0x80+8:], 0x100)   // mapping size
			le.PutUint64(b[0x80+24:], 0x180)  // slide info offset
			le.PutUint64(b[0x80+32:], 0x40)   // slide info size
			le.PutUint32(b[0x180:], 5)        // version
			le.PutUint32(b[0x180+4:], 0x1000) // page size
			le.PutUint32(b[0x180+8:], 1)      // pages
			le.PutUint16(b[0x180+24:], 0x1F8) // a chain entry with 8 bytes...
			le.PutUint64(b[0x1F8:], 1<<52)    // ...whose next is 8 bytes past the file
		}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "dyld_shared_cache_arm64e")
			if err := os.WriteFile(path, build(tc.mutate), 0o644); err != nil {
				t.Fatal(err)
			}
			err := func() (err error) {
				defer func() {
					if r := recover(); r != nil {
						t.Fatalf("prepareCacheFile panicked: %v", r)
					}
				}()
				return prepareCacheFile(path, true)
			}()
			if err == nil {
				t.Fatal("malformed cache accepted")
			}
		})
	}
}

// patchCacheFile is a cache file with the two mappings the patches below live in, and
// the firmware's words at each patch's address; the second mapping is secondSize bytes.
func patchCacheFile(secondSize uint64) []byte {
	b := make([]byte, 0x2000+secondSize)
	copy(b, "dyld_v1  arm64e")
	tbl := uint64(0x40)
	le.PutUint32(b[0x10:], uint32(tbl))
	le.PutUint32(b[0x14:], 2)
	for i, m := range []mapping{
		{addr: 0x10000, size: 0x1000, foff: 0x1000},
		{addr: 0x20000, size: secondSize, foff: 0x2000},
	} {
		p := b[tbl+uint64(i)*32:]
		le.PutUint64(p, m.addr)
		le.PutUint64(p[8:], m.size)
		le.PutUint64(p[16:], m.foff)
	}
	le.PutUint32(b[0x1040:], 0x11111111)
	le.PutUint32(b[0x2040:], 0x22222222)
	if secondSize >= 0x48 {
		le.PutUint32(b[0x2044:], 0x33333333)
	}
	return b
}

func TestApplyCodePatches(t *testing.T) {
	old := activePatches
	activePatches = []codePatch{
		{addr: 0x10040, expect: []uint32{0x11111111}, words: []uint32{0xAAAAAAAA}},
		{addr: 0x20040, expect: []uint32{0x22222222, 0x33333333}, words: []uint32{0xBBBBBBBB, 0xCCCCCCCC}},
	}
	defer func() { activePatches = old }()
	reset := func(uuid string) {
		replaced.Lock()
		replaced.uuid, replaced.words = uuid, map[uint64]uint32{}
		replaced.Unlock()
	}

	reset("")
	b := patchCacheFile(0x48)
	if n, err := applyCodePatches(b); n != 2 || err != nil {
		t.Fatalf("made %d patches, %v, want 2", n, err)
	}
	if got, want := words(b, 0x1040, 0x2040, 0x2044), []uint32{0xAAAAAAAA, 0xBBBBBBBB, 0xCCCCCCCC}; !slices.Equal(got, want) {
		t.Errorf("got %#08x, want %#08x", got, want)
	}
	if n, err := applyCodePatches(b); n != 2 || err != nil {
		t.Errorf("a second run: %d, %v", n, err)
	}

	// A patch that does not fit in the file: the ones before it are not made either, and
	// no word of them is recorded to restore (the next run would find them made already).
	reset("5d2c3c24243038ad87c8de1e45cab89c")
	b = patchCacheFile(0x44)
	if _, err := applyCodePatches(b); err == nil {
		t.Fatal("a patch past the end of the file was made")
	}
	if got := le.Uint32(b[0x1040:]); got != 0x11111111 {
		t.Errorf("the first patch was made before the second failed: %#08x", got)
	}
	replaced.Lock()
	n := len(replaced.words)
	replaced.Unlock()
	if n != 0 {
		t.Errorf("%d words of a failed run would be restored", n)
	}

	// A patch whose expect is not there: nothing is made.
	reset("")
	b = patchCacheFile(0x48)
	le.PutUint32(b[0x2044:], 0x44444444)
	if _, err := applyCodePatches(b); err == nil {
		t.Fatal("a patch whose expect is not there was made")
	}
	if got := le.Uint32(b[0x1040:]); got != 0x11111111 {
		t.Errorf("the first patch was made before the second failed: %#08x", got)
	}

	// A patch that knows the replaced code by its digest alone: made where it is that code, left
	// where it is made already, and refused, with the ones before it, where it is other code.
	activePatches = []codePatch{
		{addr: 0x10040, expect: []uint32{0x11111111}, words: []uint32{0xAAAAAAAA}},
		{addr: 0x20040, sum: "044039e6fba2f8009382a5e2da0792ca603f8f397963d58975e179f836b480d2", words: []uint32{0xBBBBBBBB, 0xCCCCCCCC}},
	}
	reset("")
	b = patchCacheFile(0x48)
	for _, run := range []string{"first", "second"} {
		if n, err := applyCodePatches(b); n != 2 || err != nil {
			t.Fatalf("the %s run made %d patches, %v, want 2", run, n, err)
		}
		if got, want := words(b, 0x2040, 0x2044), []uint32{0xBBBBBBBB, 0xCCCCCCCC}; !slices.Equal(got, want) {
			t.Errorf("the %s run: got %#08x, want %#08x", run, got, want)
		}
	}
	b = patchCacheFile(0x48)
	le.PutUint32(b[0x2044:], 0x44444444)
	if _, err := applyCodePatches(b); err == nil {
		t.Fatal("a patch over other code than its digest's was made")
	}
	if got := words(b, 0x1040, 0x2040, 0x2044); !slices.Equal(got, []uint32{0x11111111, 0x22222222, 0x44444444}) {
		t.Errorf("a refused patch left %#08x", got)
	}
	activePatches[1] = codePatch{addr: 0x20040, expect: []uint32{0x22222222, 0x33333333}, words: []uint32{0xBBBBBBBB, 0xCCCCCCCC}}

	// What a cache with a list of its own replaced, for ikernel to put back for a GPU.
	reset("5d2c3c24243038ad87c8de1e45cab89c")
	b = patchCacheFile(0x48)
	if _, err := applyCodePatches(b); err != nil {
		t.Fatal(err)
	}
	replaced.Lock()
	got := replaced.words
	replaced.Unlock()
	want := map[uint64]uint32{0x10040: 0x11111111, 0x20040: 0x22222222, 0x20044: 0x33333333}
	if !maps.Equal(got, want) {
		t.Errorf("restore words %#x, want %#x", got, want)
	}
}

// The list is an iPad's too, and fails on code it was not made for, so a patch known for the
// iPhone's cache alone is left out of every other, and where the cache cannot be told.
func TestPhonePatchesAreTheIPhonesAlone(t *testing.T) {
	old, active := codePatches, activePatches
	defer func() { codePatches, activePatches = old, active }()
	codePatches = []codePatch{{addr: 0x1000}, {addr: 0x2000, phone: true}}
	header := func(id string) []byte {
		uuid, err := hex.DecodeString(id)
		if err != nil {
			t.Fatal(err)
		}
		b := make([]byte, 0x100)
		copy(b[0x58:], uuid)
		return b
	}
	for _, c := range []struct {
		name string
		main []byte // nil: no main file
		want int
	}{
		{"iPhone", header(phoneCacheUUID), 2},
		{"another", header(strings.Repeat("ab", 16)), 1},
		{"truncated", header(phoneCacheUUID)[:0x60], 1},
		{"missing", nil, 1},
	} {
		dir := t.TempDir()
		if c.main != nil {
			if err := os.WriteFile(filepath.Join(dir, "dyld_shared_cache_arm64e"), c.main, 0o644); err != nil {
				t.Fatal(err)
			}
		}
		selectCodePatches(dir)
		if len(activePatches) != c.want || activePatches[0].addr != 0x1000 {
			t.Errorf("%s: patches %v, want %d", c.name, activePatches, c.want)
		}
	}
}

func TestPhoneAndPadDisplayPatches(t *testing.T) {
	old := activePatches
	defer func() { activePatches = old }()
	dir := t.TempDir()
	const unknown = "00000000000000000000000000000000"
	for _, uuid := range []string{phoneCacheUUID, padCacheUUID, unknown} {
		header := make([]byte, 0x68)
		id, err := hex.DecodeString(uuid)
		if err != nil {
			t.Fatal(err)
		}
		copy(header[0x58:], id)
		if err := os.WriteFile(filepath.Join(dir, "dyld_shared_cache_arm64e"), header, 0644); err != nil {
			t.Fatal(err)
		}
		selectCodePatches(dir)
		if found := slices.ContainsFunc(activePatches, func(p codePatch) bool { return p.addr == 0x1A88B49DC }); found != (uuid != unknown) {
			t.Errorf("cache %s selected snapshot gamut patch: %t", uuid, found)
		}
		for _, addr := range []uint64{0x18BFF7CAC, 0x18C07A738, 0x227045778, 0x2270457B8, 0x1C5B15168, layeredIconPC} {
			found := slices.ContainsFunc(activePatches, func(p codePatch) bool { return p.addr == addr })
			if found != (uuid == phoneCacheUUID) {
				t.Errorf("cache %s selected patch %#x: %t", uuid, addr, found)
			}
		}
	}
}

func TestCPUOverlay(t *testing.T) {
	dir := t.TempDir()
	main := filepath.Join(dir, "dyld_shared_cache_arm64e")
	path := filepath.Join(dir, cpuFile)
	apps := filepath.Join(dir, cpuAppsFile)
	write := func(name string, b []byte) {
		t.Helper()
		if err := os.WriteFile(name, b, 0600); err != nil {
			t.Fatal(err)
		}
	}
	header := make([]byte, 0x100)
	write(main, header)
	if err := saveCPUOverlay(dir); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(path); !os.IsNotExist(err) {
		t.Fatal("overlay for an unknown UUID")
	}
	if _, err := os.Stat(apps); !os.IsNotExist(err) {
		t.Fatal("app overlay for an unknown UUID")
	}

	id, _ := hex.DecodeString(phoneCacheUUID)
	copy(header[0x58:], id)
	write(main, header)
	b := patchCacheFile(0x48)
	le.PutUint32(b[0x40+28:], 5)
	sum := sha256.Sum256(b[0x1040:0x1044])
	old, active := codePatches, activePatches
	defer func() { codePatches, activePatches = old, active }()
	codePatches = []codePatch{
		{cpuSubcache: ".36", addr: 0x10040, sum: hex.EncodeToString(sum[:]), words: []uint32{0x11110000}},
		{cpuSubcache: ".17", padCPU: true, addr: 0x30040, sum: hex.EncodeToString(sum[:]), words: []uint32{0x22220000}},
		{cpuSubcache: ".28", cpuApp: true, addr: 0x40040, sum: hex.EncodeToString(sum[:]), words: []uint32{0x33330000}},
	}
	activePatches = codePatches
	unchanged := slices.Clone(b)
	if _, err := applyCodePatches(b); err != nil || !bytes.Equal(b, unchanged) {
		t.Fatal("CPU-only change reached the shared cache")
	}
	write(main+".36", b)
	le.PutUint64(unchanged[0x40:], 0x40000)
	write(main+".28", unchanged)
	le.PutUint64(unchanged[0x40:], 0x30000)
	b = slices.Clone(unchanged)
	b[0x1040]++
	write(main+".17", b)
	if saveCPUOverlay(dir) == nil {
		t.Fatal("accepted different code")
	}
	if _, err := os.Stat(path); !os.IsNotExist(err) {
		t.Fatal("part of an overlay was published")
	}
	write(main+".17", unchanged)
	for range 2 {
		if err := saveCPUOverlay(dir); err != nil {
			t.Fatal(err)
		}
		got, err := os.ReadFile(path)
		if err != nil || string(got) != "uuid "+phoneCacheUUID+"\n10040 11110000\n30040 22220000\nend\n" {
			t.Fatalf("bad CPU file %q, %v", got, err)
		}
		got, err = os.ReadFile(apps)
		if err != nil || string(got) != "uuid "+phoneCacheUUID+"\n40040 33330000\nend\n" {
			t.Fatalf("bad CPU app file %q, %v", got, err)
		}
	}
	write(main+".17", b)
	if saveCPUOverlay(dir) == nil {
		t.Fatal("accepted changed code after an update")
	}
	if _, err := os.Stat(path); !os.IsNotExist(err) {
		t.Fatal("stale CPU overlay remains")
	}
	write(main+".17", unchanged)
	le.PutUint64(b[0x40:], 0x40000)
	write(main+".28", b)
	if saveCPUOverlay(dir) == nil {
		t.Fatal("accepted changed app code")
	}
	if _, err := os.Stat(apps); !os.IsNotExist(err) {
		t.Fatal("stale CPU app overlay remains")
	}
	id, _ = hex.DecodeString(padCacheUUID)
	copy(header[0x58:], id)
	write(main, header)
	if err := saveCPUOverlay(dir); err != nil {
		t.Fatal(err)
	}
	if got, err := os.ReadFile(path); err != nil || string(got) != "uuid "+padCacheUUID+"\n30040 22220000\nend\n" {
		t.Fatalf("pad must only get shared targets: %q, %v", got, err)
	}
	if _, err := os.Stat(apps); !os.IsNotExist(err) {
		t.Fatal("app overlay written for pad UUID")
	}
	le.PutUint64(b[0x40:], 0x30000)
	write(main+".17", b)
	if saveCPUOverlay(dir) == nil {
		t.Fatal("accepted changed pad code after an update")
	}
	if _, err := os.Stat(path); !os.IsNotExist(err) {
		t.Fatal("stale pad CPU overlay remains")
	}
}

// PACGA becomes the UDF that names its registers only with Options.SoftPacga.
func TestWallpaperMetadataPreparationPaths(t *testing.T) {
	// The two addresses the PhotosFormats patch is made at. It is applied to PhotosPosterProvider's
	// private mappings alone, so the cache on disk must keep the words it was shipped with: the
	// test writes known ones there, inside mappings the header declares, and every preparation
	// path has to leave them as they are. The cache is sparse - a header and the two pages the
	// patch sites fall in.
	const (
		proxy    = 0x1b41a920c
		exporter = 0x1b41b2574
		marker   = 0x5eed1234
		page     = 0x1000
		size     = exporter + 2*page
	)
	uuid := []byte{0x20, 0x31, 0xcc, 0x2c, 0xa3, 0x38, 0x37, 0x4f,
		0xac, 0x86, 0xd0, 0x4d, 0x7e, 0x4b, 0x2b, 0x5c}
	writeCache := func(dir string, id []byte) {
		t.Helper()
		if err := os.MkdirAll(dir, 0o755); err != nil {
			t.Fatal(err)
		}
		f, err := os.Create(filepath.Join(dir, "dyld_shared_cache_arm64e"))
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		if err := f.Truncate(size); err != nil {
			t.Fatal(err)
		}
		hdr := make([]byte, 0x1000)
		copy(hdr, "dyld_v1  arm64e")
		binary.LittleEndian.PutUint32(hdr[0x10:], 0x800) // mappingOffset
		binary.LittleEndian.PutUint32(hdr[0x14:], 2)     // mappingCount
		put := func(at int, address, length, fileOffset uint64) {
			b := hdr[at : at+32]
			binary.LittleEndian.PutUint64(b[0:], address)
			binary.LittleEndian.PutUint64(b[8:], length)
			binary.LittleEndian.PutUint64(b[16:], fileOffset)
			binary.LittleEndian.PutUint32(b[24:], 5) // maxProt
			binary.LittleEndian.PutUint32(b[28:], 5) // initProt
		}
		put(0x800, proxy&^0xfff, page, proxy&^0xfff)
		put(0x800+32, exporter&^0xfff, page, exporter&^0xfff)
		copy(hdr[0x58:], id)
		if _, err := f.WriteAt(hdr, 0); err != nil {
			t.Fatal(err)
		}
		word := make([]byte, 4)
		binary.LittleEndian.PutUint32(word, marker)
		for _, off := range []int64{proxy, exporter} {
			if _, err := f.WriteAt(word, off); err != nil {
				t.Fatal(err)
			}
		}
	}
	readPatchSites := func(dir string) [2]uint32 {
		t.Helper()
		f, err := os.Open(filepath.Join(dir, "dyld_shared_cache_arm64e"))
		if err != nil {
			t.Fatal(err)
		}
		defer f.Close()
		var got [2]uint32
		for i, off := range []int64{proxy, exporter} {
			b := make([]byte, 4)
			if _, err := f.ReadAt(b, off); err != nil {
				t.Fatal(err)
			}
			got[i] = binary.LittleEndian.Uint32(b)
		}
		return got
	}
	readMetadata := func(dir string) []byte {
		t.Helper()
		got, err := os.ReadFile(filepath.Join(dir, wallpaperCacheMetadata))
		if err != nil {
			t.Fatal(err)
		}
		return got
	}
	fresh, patchOnly, upgrade := t.TempDir(), t.TempDir(), t.TempDir()
	upgradeCache := filepath.Join(upgrade, "private/preboot/Cryptexes/OS", iosCacheDir)
	for _, dir := range []string{fresh, patchOnly, upgradeCache} {
		writeCache(dir, uuid)
	}
	if err := prepareCache(fresh, nil); err != nil {
		t.Fatal(err)
	}
	if err := patchCache(patchOnly); err != nil {
		t.Fatal(err)
	}
	if err := refreshWallpaperCacheMetadata(upgrade); err != nil {
		t.Fatal(err)
	}
	want := readMetadata(fresh)
	if len(want) != 264 || string(want[:8]) != "IDRJPEG1" ||
		le.Uint64(want[32:]) != 0x1b41a920c || le.Uint32(want[248:]) != 0xf0165188 {
		t.Fatalf("unexpected process patch metadata: %x", want)
	}
	for _, dir := range []string{fresh, patchOnly, upgradeCache} {
		if got := readMetadata(dir); string(got) != string(want) {
			t.Fatalf("%s produced different metadata", dir)
		}
		if got := readPatchSites(dir); got != [2]uint32{marker, marker} {
			t.Fatalf("%s left the wallpaper patch in the cache on disk: %x", dir, got)
		}
	}
	other := t.TempDir()
	otherUUID := append([]byte(nil), uuid...)
	otherUUID[0] ^= 1
	writeCache(other, otherUUID)
	if err := patchCache(other); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(other, wallpaperCacheMetadata)); !os.IsNotExist(err) {
		t.Fatalf("unexpected metadata for another cache: %v", err)
	}
}
