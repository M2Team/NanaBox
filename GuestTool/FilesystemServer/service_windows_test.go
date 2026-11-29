// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
//go:build windows

package main

import (
	"context"
	"errors"
	"os"
	"os/exec"
	"strings"
	"testing"
	"time"

	"golang.org/x/sys/windows"
	"golang.org/x/sys/windows/svc"
)

func receiveServiceStatus(t *testing.T, statuses <-chan svc.Status) svc.Status {
	t.Helper()
	select {
	case status := <-statuses:
		return status
	case <-time.After(3 * time.Second):
		t.Fatal("timed out waiting for service status")
		return svc.Status{}
	}
}

func TestServiceHandlerStartInterrogateAndStopShutdown(t *testing.T) {
	for _, command := range []svc.Cmd{svc.Stop, svc.Shutdown} {
		t.Run(map[svc.Cmd]string{svc.Stop: "stop", svc.Shutdown: "shutdown"}[command], func(t *testing.T) {
			started := make(chan struct{})
			ready := make(chan func(), 1)
			canceled := make(chan struct{})
			h := &serviceHandler{run: func(ctx context.Context, markReady func()) error {
				close(started)
				ready <- markReady
				<-ctx.Done()
				close(canceled)
				return nil
			}}
			requests := make(chan svc.ChangeRequest)
			statuses := make(chan svc.Status, 8)
			type result struct {
				stop bool
				code uint32
			}
			done := make(chan result, 1)
			go func() {
				stop, code := h.Execute(nil, requests, statuses)
				done <- result{stop: stop, code: code}
			}()
			if got := receiveServiceStatus(t, statuses); got.State != svc.StartPending {
				t.Fatalf("initial state=%v, want StartPending", got.State)
			}
			<-started
			(<-ready)()
			if got := receiveServiceStatus(t, statuses); got.State != svc.Running || got.Accepts&(svc.AcceptStop|svc.AcceptShutdown) != svc.AcceptStop|svc.AcceptShutdown {
				t.Fatalf("ready state=%+v, want Running accepting stop/shutdown", got)
			}
			requests <- svc.ChangeRequest{Cmd: svc.Interrogate}
			if got := receiveServiceStatus(t, statuses); got.State != svc.Running {
				t.Fatalf("interrogate state=%v, want Running", got.State)
			}
			requests <- svc.ChangeRequest{Cmd: command}
			if got := receiveServiceStatus(t, statuses); got.State != svc.StopPending {
				t.Fatalf("stop state=%v, want StopPending", got.State)
			}
			select {
			case <-canceled:
			case <-time.After(3 * time.Second):
				t.Fatal("stop/shutdown did not cancel service context")
			}
			select {
			case got := <-done:
				if got.stop || got.code != 0 {
					t.Fatalf("Execute returned stop=%v code=%d, want false/0", got.stop, got.code)
				}
			case <-time.After(3 * time.Second):
				t.Fatal("Execute did not return after runner stopped")
			}
		})
	}
}

func TestServiceHandlerRunnerFailureAndClosedRequests(t *testing.T) {
	t.Run("runner failure", func(t *testing.T) {
		h := &serviceHandler{run: func(context.Context, func()) error { return errors.New("fake failure") }}
		requests := make(chan svc.ChangeRequest)
		statuses := make(chan svc.Status, 4)
		done := make(chan [2]uint32, 1)
		go func() {
			stop, code := h.Execute(nil, requests, statuses)
			var stopValue uint32
			if stop {
				stopValue = 1
			}
			done <- [2]uint32{stopValue, code}
		}()
		_ = receiveServiceStatus(t, statuses)
		select {
		case got := <-done:
			if got != [2]uint32{1, 1} {
				t.Fatalf("failure result=%v, want stop=true/code=1", got)
			}
		case <-time.After(3 * time.Second):
			t.Fatal("Execute did not report runner failure")
		}
	})

	t.Run("closed request channel", func(t *testing.T) {
		ctxDone := make(chan struct{})
		h := &serviceHandler{run: func(ctx context.Context, _ func()) error {
			<-ctx.Done()
			close(ctxDone)
			return nil
		}}
		requests := make(chan svc.ChangeRequest)
		statuses := make(chan svc.Status, 2)
		done := make(chan uint32, 1)
		go func() {
			_, code := h.Execute(nil, requests, statuses)
			done <- code
		}()
		_ = receiveServiceStatus(t, statuses)
		close(requests)
		select {
		case <-ctxDone:
		case <-time.After(3 * time.Second):
			t.Fatal("closed requests did not cancel runner")
		}
		select {
		case code := <-done:
			if code != 0 && code != uint32(windows.ERROR_SERVICE_NOT_ACTIVE) {
				t.Fatalf("closed requests returned code %d", code)
			}
		case <-time.After(3 * time.Second):
			t.Fatal("Execute did not return after request channel closed")
		}
	})
}

func TestValidServiceName(t *testing.T) {
	for _, name := range []string{"A", "NanaBoxGuestFiles", "Svc-01", "Svc_01", strings.Repeat("a", 128)} {
		if !validServiceName(name) {
			t.Errorf("validServiceName(%q)=false", name)
		}
	}
	for _, name := range []string{"", strings.Repeat("a", 129), "has space", "has.dot", "has/slash", "has\\slash", "has:colon", "雪", "bad\x00name"} {
		if validServiceName(name) {
			t.Errorf("validServiceName(%q)=true", name)
		}
	}
}

func TestServiceCLIRejectsTestTCP(t *testing.T) {
	const helperEnv = "NANABOX_SERVICE_CLI_HELPER"
	if os.Getenv(helperEnv) == "1" {
		os.Args = []string{"guest-files-test", "-root", `C:\`, "-service", "-test-tcp", "127.0.0.1:0"}
		main()
		os.Exit(99)
	}
	cmd := exec.Command(os.Args[0], "-test.run=^TestServiceCLIRejectsTestTCP$")
	cmd.Env = append(os.Environ(), helperEnv+"=1")
	output, err := cmd.CombinedOutput()
	var exitErr *exec.ExitError
	if !errors.As(err, &exitErr) || exitErr.ExitCode() != 2 {
		t.Fatalf("service+test-tcp exit=%v output=%s, want exit 2", err, output)
	}
	if !strings.Contains(string(output), "service mode requires a valid service name and the parent-only transport") {
		t.Fatalf("unexpected rejection output: %s", output)
	}
}
