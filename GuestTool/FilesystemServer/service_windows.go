// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"context"
	"fmt"
	"os"
	"sync"
	"time"
	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
)

type serviceHandler struct{ run serviceRun }

func (h *serviceHandler) Execute(_ []string, requests <-chan svc.ChangeRequest, statuses chan<- svc.Status) (bool, uint32) {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	ready := make(chan struct{})
	done := make(chan error, 1)
	var once sync.Once
	go func() { done <- h.run(ctx, func() { once.Do(func() { close(ready) }) }) }()
	status := svc.Status{State: svc.StartPending, CheckPoint: 1, WaitHint: 15000}
	statuses <- status
	ticker := time.NewTicker(time.Second)
	defer ticker.Stop()
	var stopping time.Time
	for {
		select {
		case <-ready:
			ready = nil
			if status.State == svc.StartPending {
				status = svc.Status{State: svc.Running, Accepts: svc.AcceptStop | svc.AcceptShutdown}
				statuses <- status
			}
		case request, ok := <-requests:
			if !ok {
				cancel()
				return false, uint32(windows.ERROR_SERVICE_NOT_ACTIVE)
			}
			switch request.Cmd {
			case svc.Interrogate:
				statuses <- status
			case svc.Stop, svc.Shutdown:
				if status.State != svc.StopPending {
					status = svc.Status{State: svc.StopPending, CheckPoint: 1, WaitHint: 15000}
					statuses <- status
					stopping = time.Now()
					cancel()
				}
			}
		case err := <-done:
			if err != nil {
				fmt.Fprintln(os.Stderr, "guest filesystem service:", err)
				return true, 1
			}
			return false, 0
		case <-ticker.C:
			if status.State == svc.StartPending || status.State == svc.StopPending {
				status.CheckPoint++
				statuses <- status
			}
			if !stopping.IsZero() && time.Since(stopping) > 30*time.Second {
				return false, uint32(windows.ERROR_TIMEOUT)
			}
		}
	}
}
func platformService(name string, run serviceRun) error {
	return svc.Run(name, &serviceHandler{run: run})
}
