// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"bytes"
	"encoding/hex"
	"os"
	"path/filepath"
	"syscall"
	"testing"

	"github.com/blacktop/go-plist"
)

func macAutoTestRoot(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	cs := filepath.Join(root, "System/Library/CoreServices")
	if err := os.MkdirAll(cs, 0o755); err != nil {
		t.Fatal(err)
	}
	b, err := plist.Marshal(map[string]any{"ProductName": "macOS"}, plist.XMLFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(cs, "SystemVersion.plist"), b, 0o644); err != nil {
		t.Fatal(err)
	}
	return root
}

// macAutoWriteDarwin writes a darwin user record whose ShadowHashData matches pw.
func macAutoWriteDarwin(t *testing.T, root, pw string, hint []string) string {
	t.Helper()
	salt := []byte("autologin-test-salt-32-bytes!!")
	entropy := pbkdf2SHA512([]byte(pw), salt, 1024, 128)
	shadowBytes, err := plist.Marshal(map[string]any{
		"SALTED-SHA512-PBKDF2": map[string]any{
			"entropy":    entropy,
			"iterations": 1024,
			"salt":       salt,
		},
	}, plist.BinaryFormat)
	if err != nil {
		t.Fatal(err)
	}
	rec := map[string]any{
		"name":           []string{"darwin"},
		"realname":       []string{"Darwin"},
		"uid":            []string{"501"},
		"hint":           hint,
		"ShadowHashData": [][]byte{shadowBytes},
	}
	p := filepath.Join(root, "private/var/db/dslocal/nodes/Default/users/darwin.plist")
	if err := os.MkdirAll(filepath.Dir(p), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := writePlist(p, rec); err != nil {
		t.Fatal(err)
	}
	if err := os.Chmod(p, 0o600); err != nil {
		t.Fatal(err)
	}
	return p
}

func macAutoTestKcDecode(t *testing.T, data []byte) string {
	t.Helper()
	if len(data)%12 != 0 || len(data) == 0 {
		t.Fatalf("kcpassword length = %d, want a positive multiple of 12", len(data))
	}
	key := []byte{0x7D, 0x89, 0x52, 0x23, 0xD2, 0xBC, 0xDD, 0xEA, 0xA3, 0xB9, 0x1F}
	out := make([]byte, len(data))
	for i, b := range data {
		out[i] = b ^ key[i%len(key)]
	}
	i := bytes.IndexByte(out, 0)
	if i < 0 {
		t.Fatalf("decoded kcpassword has no NUL terminator: %q", out)
	}
	return string(out[:i])
}

func TestEncodeKcpassword(t *testing.T) {
	// The observed macOS bytes for the seeded "darwin" password: NUL-terminated,
	// zero-padded to 12 bytes, XORed with the fixed 11-byte key.
	got := encodeKcpassword("darwin")
	if want := "19e82054bbd2ddeaa3b91f7d"; hex.EncodeToString(got) != want {
		t.Errorf("encodeKcpassword(darwin) = %x, want %s", got, want)
	}
	if got := macAutoTestKcDecode(t, encodeKcpassword("darwin")); got != "darwin" {
		t.Errorf("decoded = %q, want darwin", got)
	}
	// A full 12-byte block still gets a NUL terminator and grows to 24 bytes.
	if got := macAutoTestKcDecode(t, encodeKcpassword("abcdefghijkl")); got != "abcdefghijkl" {
		t.Errorf("decoded 12-char password = %q", got)
	}
	if got := len(encodeKcpassword("abcdefghijkl")); got != 24 {
		t.Errorf("12-char kcpassword length = %d, want 24", got)
	}
}

func TestApplyMacAutoLogin(t *testing.T) {
	t.Run("arms auto-login, removes the seeded hint, writes kcpassword", func(t *testing.T) {
		root := macAutoTestRoot(t)
		userPath := macAutoWriteDarwin(t, root, "darwin", []string{macPasswordHint})
		lwPath := filepath.Join(root, "Library/Preferences/com.apple.loginwindow.plist")
		if err := os.MkdirAll(filepath.Dir(lwPath), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := writePlist(lwPath, map[string]any{
			"lastUserName":    "darwin",
			"RecentUsers":     []string{"darwin"},
			"LoginwindowText": macPasswordHint,
			"lastLoginPanic":  true,
		}); err != nil {
			t.Fatal(err)
		}

		oldMask := syscall.Umask(0o077)
		defer syscall.Umask(oldMask)

		if err := refreshMacAutoLogin(root); err != nil {
			t.Fatalf("refreshMacAutoLogin: %v", err)
		}

		rawLW, err := os.ReadFile(lwPath)
		if err != nil {
			t.Fatal(err)
		}
		var lw map[string]any
		if _, err := plist.Unmarshal(rawLW, &lw); err != nil {
			t.Fatal(err)
		}
		if lw["autoLoginUser"] != "darwin" {
			t.Errorf("autoLoginUser = %#v, want darwin", lw["autoLoginUser"])
		}
		if uid, ok := plistInt(lw["autoLoginUserUID"]); !ok || uid != 501 {
			t.Errorf("autoLoginUserUID = %#v, want 501", lw["autoLoginUserUID"])
		}
		if v, ok := lw["autoLoginUserScreenLocked"].(bool); !ok || v {
			t.Errorf("autoLoginUserScreenLocked = %#v, want false", lw["autoLoginUserScreenLocked"])
		}
		if v, ok := lw["DisableFDEAutoLogin"].(bool); !ok || v {
			t.Errorf("DisableFDEAutoLogin = %#v, want false", lw["DisableFDEAutoLogin"])
		}
		if _, ok := lw["lastLoginPanic"]; ok {
			t.Error("lastLoginPanic was not cleared")
		}
		if _, ok := lw["LoginwindowText"]; ok {
			t.Error("the seeded LoginwindowText password banner was not removed")
		}
		if lw["lastUserName"] != "darwin" {
			t.Errorf("lastUserName = %#v, want preserved", lw["lastUserName"])
		}
		if st, err := os.Stat(lwPath); err != nil {
			t.Fatal(err)
		} else if st.Mode().Perm() != 0o644 {
			t.Errorf("loginwindow plist mode = %v, want 0644", st.Mode().Perm())
		}

		kcPath := filepath.Join(root, "private/etc/kcpassword")
		kc, err := os.ReadFile(kcPath)
		if err != nil {
			t.Fatalf("read kcpassword: %v", err)
		}
		if want := "19e82054bbd2ddeaa3b91f7d"; hex.EncodeToString(kc) != want {
			t.Errorf("kcpassword = %x, want %s", kc, want)
		}
		if st, err := os.Stat(kcPath); err != nil {
			t.Fatal(err)
		} else if st.Mode().Perm() != 0o600 {
			t.Errorf("kcpassword mode = %v, want 0600", st.Mode().Perm())
		}

		rawUser, err := os.ReadFile(userPath)
		if err != nil {
			t.Fatal(err)
		}
		var user map[string]any
		if _, err := plist.Unmarshal(rawUser, &user); err != nil {
			t.Fatal(err)
		}
		if _, ok := user["hint"]; ok {
			t.Error("darwin user hint was not removed")
		}
		if _, ok := user["ShadowHashData"]; !ok {
			t.Error("darwin password hash was lost")
		}

		stamp, err := os.ReadFile(filepath.Join(root, macAutoLoginStamp))
		if err != nil || string(stamp) != macAutoLoginVersion {
			t.Errorf("stamp = %q (%v), want %q", stamp, err, macAutoLoginVersion)
		}

		// A later failed login latches lastLoginPanic; the next start clears it.
		if err := writePlist(lwPath, lw); err != nil {
			t.Fatal(err)
		}
		lw["lastLoginPanic"] = true
		if err := writePlist(lwPath, lw); err != nil {
			t.Fatal(err)
		}
		if err := refreshMacAutoLogin(root); err != nil {
			t.Fatalf("refreshMacAutoLogin (clear latch): %v", err)
		}
		rawLW, _ = os.ReadFile(lwPath)
		lw = nil
		if _, err := plist.Unmarshal(rawLW, &lw); err != nil {
			t.Fatal(err)
		}
		if _, ok := lw["lastLoginPanic"]; ok {
			t.Error("refreshMacAutoLogin did not clear a later lastLoginPanic")
		}

		// Removing autoLoginUser opts out: a later start must not re-arm it.
		delete(lw, "autoLoginUser")
		if err := writePlist(lwPath, lw); err != nil {
			t.Fatal(err)
		}
		if err := refreshMacAutoLogin(root); err != nil {
			t.Fatalf("refreshMacAutoLogin (opt-out): %v", err)
		}
		rawLW, _ = os.ReadFile(lwPath)
		lw = nil
		if _, err := plist.Unmarshal(rawLW, &lw); err != nil {
			t.Fatal(err)
		}
		if _, ok := lw["autoLoginUser"]; ok {
			t.Error("autoLoginUser was re-added after the user opted out")
		}
	})

	t.Run("leaves custom password and custom hint alone", func(t *testing.T) {
		root := macAutoTestRoot(t)
		userPath := macAutoWriteDarwin(t, root, "not-darwin", []string{"custom hint"})
		lwPath := filepath.Join(root, "Library/Preferences/com.apple.loginwindow.plist")
		if err := os.MkdirAll(filepath.Dir(lwPath), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := writePlist(lwPath, map[string]any{"LoginwindowText": "Custom Banner"}); err != nil {
			t.Fatal(err)
		}
		if err := refreshMacAutoLogin(root); err != nil {
			t.Fatalf("refreshMacAutoLogin: %v", err)
		}
		rawLW, _ := os.ReadFile(lwPath)
		var lw map[string]any
		if _, err := plist.Unmarshal(rawLW, &lw); err != nil {
			t.Fatal(err)
		}
		if _, ok := lw["autoLoginUser"]; ok {
			t.Error("auto-login armed for a non-default password")
		}
		if lw["LoginwindowText"] != "Custom Banner" {
			t.Errorf("custom banner changed: %#v", lw["LoginwindowText"])
		}
		if _, err := os.Stat(filepath.Join(root, "private/etc/kcpassword")); !os.IsNotExist(err) {
			t.Errorf("kcpassword written for a non-default password (err=%v)", err)
		}
		rawUser, _ := os.ReadFile(userPath)
		var user map[string]any
		if _, err := plist.Unmarshal(rawUser, &user); err != nil {
			t.Fatal(err)
		}
		if hint := plistStringSlice(user["hint"]); len(hint) != 1 || hint[0] != "custom hint" {
			t.Errorf("custom hint changed: %#v", user["hint"])
		}
		if _, err := os.Stat(filepath.Join(root, macAutoLoginStamp)); !os.IsNotExist(err) {
			t.Errorf("stamp written for a non-default password (err=%v)", err)
		}
	})
}
