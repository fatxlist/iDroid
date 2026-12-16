// SPDX-License-Identifier: GPL-3.0-or-later

package main

import (
	"os"
	"path/filepath"
)

// The identity file is unused for iPhone14,7 (kernel/identity.h uses its compiled-in
// phone defaults); writeIdentity removes any stale file if present.
const identityFile = "identity"

func writeIdentity(dir string, dt *dtNode) error {
	path := filepath.Join(dir, identityFile)
	if err := os.Remove(path); err != nil && !os.IsNotExist(err) {
		return err
	}
	return nil
}
