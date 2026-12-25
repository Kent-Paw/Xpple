// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"testing"
)

// A root from before the standard home folders existed gets them at fwprep job, world-traversable
// despite the app's umask; Pictures is the one Photos needs to open its library.
func TestEnsureMacHomeDirs(t *testing.T) {
	root := t.TempDir()
	if err := ensureMacHomeDirs(root); err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"Desktop", "Documents", "Downloads", "Music", "Movies", "Pictures", "Public"} {
		st, err := os.Stat(filepath.Join(root, "Users", macDefaultUser, name))
		if err != nil || !st.IsDir() {
			t.Fatalf("%s: %v", name, err)
		}
		want := os.FileMode(0o755)
		if name == "Pictures" {
			want = 0o700
		}
		if st.Mode().Perm() != want {
			t.Errorf("%s mode = %o, want %o", name, st.Mode().Perm(), want)
		}
	}
}

// Photos cannot open its library (4103) without the service photolibraryd provides.
func TestPhotoLibraryDaemonNotDisabled(t *testing.T) {
	if macDisabledAgents["com.apple.photolibraryd"] {
		t.Error("com.apple.photolibraryd is disabled: com.apple.photos.service would be missing")
	}
}
