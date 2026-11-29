// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import "errors"

func platformService(_ string, _ serviceRun) error {
	return errors.New("use the foreground command under systemd on Linux")
}
