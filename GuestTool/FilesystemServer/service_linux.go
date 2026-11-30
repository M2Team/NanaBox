// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build linux

package main

import "errors"

func platformService(_ string, _ serviceRun) error {
	return errors.New("run the foreground command under the guest service supervisor or supported Linux init manager")
}
