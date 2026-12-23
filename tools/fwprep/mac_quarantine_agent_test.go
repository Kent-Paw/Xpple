// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/blacktop/go-plist"
)

// TestRefreshMacLaunchdKeepsQuarantineResolver covers the upgrade path for roots pruned
// before com.apple.coreservices.uiagent was kept: Gatekeeper's quarantine-resolver and
// code-evaluation XPC services are served by that agent. Without it, opening a .dmg that
// Safari downloaded (it carries the quarantine xattr) reports the image as damaged.
func TestRefreshMacLaunchdKeepsQuarantineResolver(t *testing.T) {
	if macDisabledAgents["com.apple.coreservices.uiagent"] {
		t.Fatal("com.apple.coreservices.uiagent must not be disabled: DiskImageMounter needs its quarantine-resolver")
	}

	root := t.TempDir()
	for _, rel := range []string{
		"System/Library/xpc",
		"System/Library/LaunchAgents",
		"System/Library/LaunchAgents.orig",
		"System/Library/LaunchDaemons",
		"System/Library/LaunchDaemons.orig",
	} {
		if err := os.MkdirAll(filepath.Join(root, rel), 0o755); err != nil {
			t.Fatal(err)
		}
	}
	const program = "/System/Library/CoreServices/CoreServicesUIAgent.app/Contents/MacOS/CoreServicesUIAgent"
	if err := os.MkdirAll(filepath.Join(root, filepath.Dir(program)), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, program), []byte("binary"), 0o755); err != nil {
		t.Fatal(err)
	}

	job := map[string]any{
		"Label":     "com.apple.coreservices.uiagent",
		"Program":   program,
		"RunAtLoad": true,
		"MachServices": map[string]any{
			"com.apple.coreservices.code-evaluation":     true,
			"com.apple.coreservices.quarantine-resolver": true,
		},
	}
	raw, err := plist.Marshal(job, plist.XMLFormat)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(root, "System/Library/LaunchAgents.orig/com.apple.coreservices.uiagent.plist"),
		raw, 0o444); err != nil {
		t.Fatal(err)
	}
	// launchd's cache keeps agents and daemons together in "LaunchDaemons"; the key's path
	// says which directory the job's plist is in.
	if err := writePlist(filepath.Join(root, "System/Library/xpc/launchd.plist.orig"),
		map[string]any{"LaunchDaemons": map[string]any{
			"/System/Library/LaunchAgents/com.apple.coreservices.uiagent.plist": job,
		}}); err != nil {
		t.Fatal(err)
	}
	if err := writePlist(filepath.Join(root, "System/Library/xpc/launchd.plist"),
		map[string]any{"LaunchDaemons": map[string]any{}}); err != nil {
		t.Fatal(err)
	}
	// A root from the previous prune version: refreshMacLaunchd must re-prune it.
	if err := os.WriteFile(filepath.Join(root, "System/Library/xpc/.launchd.pruned"),
		[]byte("mac-15\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := refreshMacLaunchd(root); err != nil {
		t.Fatalf("refreshMacLaunchd: %v", err)
	}

	got, err := os.ReadFile(filepath.Join(root, "System/Library/LaunchAgents/com.apple.coreservices.uiagent.plist"))
	if err != nil {
		t.Fatalf("com.apple.coreservices.uiagent.plist not restored: %v", err)
	}
	var back map[string]any
	if _, err := plist.Unmarshal(got, &back); err != nil {
		t.Fatal(err)
	}
	if back["Label"] != "com.apple.coreservices.uiagent" {
		t.Fatalf("restored job has label %v", back["Label"])
	}
	if ms, _ := back["MachServices"].(map[string]any); ms["com.apple.coreservices.quarantine-resolver"] != true {
		t.Fatal("the restored agent lost its quarantine-resolver MachService")
	}
	if back["RunAtLoad"] != nil || back["KeepAlive"] != nil {
		t.Fatal("the agent should stay on demand, not start at boot")
	}

	rawCache, err := os.ReadFile(filepath.Join(root, "System/Library/xpc/launchd.plist"))
	if err != nil {
		t.Fatal(err)
	}
	var doc map[string]any
	if _, err := plist.Unmarshal(rawCache, &doc); err != nil {
		t.Fatal(err)
	}
	lds, _ := doc["LaunchDaemons"].(map[string]any)
	cached, _ := lds["/System/Library/LaunchAgents/com.apple.coreservices.uiagent.plist"].(map[string]any)
	if cached == nil {
		t.Fatal("com.apple.coreservices.uiagent missing from the launchd.plist cache")
	}
	if ms, _ := cached["MachServices"].(map[string]any); ms["com.apple.coreservices.quarantine-resolver"] != true {
		t.Fatal("the cached agent lost its quarantine-resolver MachService")
	}
}
