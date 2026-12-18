// SPDX-License-Identifier: GPL-3.0-or-later

package main

// A device tree of one node: its name.
func tinyTree() []byte {
	b := u32(1)
	b = append(b, u32(0)...)
	name := make([]byte, 32)
	copy(name, "name")
	b = append(b, name...)
	b = append(b, u32(12)...)
	return append(b, []byte("device-tree\x00")...)
}
