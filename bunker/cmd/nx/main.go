// The NRO exchanges unframed protobuf messages with this serial task. No
// Linux kernel, sockets or virtual CPU are required on the console.
package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"io"
	"log"
	"lunar-tear/server/internal/bunkertext"
	"lunar-tear/server/internal/gametime"
	"lunar-tear/server/internal/masterdata/memorydb"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
	goruntime "runtime"
	"runtime/debug"
	"syscall"
	"unsafe"
)

type source int

func ptr(b []byte) uintptr { return uintptr(unsafe.Pointer(unsafe.SliceData(b))) }
func (s source) ReadAt(buf []byte, off int64) (int, error) {
	n, _, errno := syscall.RawSyscall6(1003, ptr(buf), uintptr(len(buf)), uintptr(off), uintptr(s), 0, 0)
	goruntime.KeepAlive(buf)
	if errno != 0 {
		return 0, errno
	}
	if n != uintptr(len(buf)) {
		return int(n), io.ErrUnexpectedEOF
	}
	return int(n), nil
}
func persist(data []byte) error {
	_, _, errno := syscall.RawSyscall(1001, ptr(data), uintptr(len(data)), 0)
	goruntime.KeepAlive(data)
	if errno != 0 {
		return errno
	}
	return nil
}
func boot(v []byte) (*engine, error) {
	if len(v) != 25 {
		return nil, fmt.Errorf("open record")
	}
	get := binary.LittleEndian.Uint64
	id, ms, n := int64(get(v)), int64(get(v[8:])), get(v[16:])
	if n == 0 || n > 16<<20 {
		return nil, fmt.Errorf("snapshot length")
	}
	raw := make([]byte, n)
	if _, err := source(1).ReadAt(raw, 0); err != nil {
		return nil, err
	}
	if err := memorydb.InitSource(source(0), ms); err != nil {
		return nil, err
	}
	h, err := runtime.NewEmbeddedHolder()
	if err != nil {
		return nil, err
	}
	db := new(repo)
	if v[24] == 1 {
		db.u, err = restore(raw, id)
	} else {
		db.u, err = migrate(raw, id)
	}
	if err != nil {
		return nil, err
	}
	e := makeEngine(db, h, persist)
	prepareProfile(&db.u, h, gametime.NowMillis())
	goruntime.GC()
	return e, nil
}

type diagnostics struct{}

func (diagnostics) Write(p []byte) (int, error) {
	if bytes.HasPrefix(p, []byte("NX ")) || bytes.Contains(p, []byte(" PANIC: ")) {
		syscall.RawSyscall(syscall.SYS_WRITE, 2, ptr(p), uintptr(min(len(p), 1400)))
		goruntime.KeepAlive(p)
	}
	return len(p), nil
}
func main() {
	log.SetFlags(0)
	log.SetOutput(diagnostics{})
	var e *engine
	buf := make([]byte, 4<<20+2048)
	var response []byte
	var code, namesLen uintptr
	for {
		n, _, err := syscall.RawSyscall6(1000, ptr(buf), uintptr(len(buf)), code, ptr(response), uintptr(len(response)), namesLen)
		goruntime.KeepAlive(response)
		if err != 0 || n > uintptr(len(buf)) {
			return
		}
		response = nil
		code = 0
		namesLen = 0
		func() {
			defer func() {
				if v := recover(); v != nil {
					code = 13
					log.Printf("NX panic %v %s", v, debug.Stack())
				}
			}()
			name, body, ok := bytes.Cut(buf[:n], []byte{0})
			if !ok {
				code = 3
				return
			}
			path := string(name)
			var problem error
			if e == nil && path == "@open" {
				e, problem = boot(body)
				if problem == nil {
					log.Printf("NX loaded %d RPCs scene=%d tables=%d", len(e.api), e.db.u.MainQuest.CurrentQuestSceneId, memorydb.TableCount())
				}
			} else if e != nil && path == "@language" {
				problem = bunkertext.InstallLocal(body)
			} else if e == nil {
				problem = status.Error(codes.FailedPrecondition, "not open")
			} else {
				var out []byte
				var names string
				out, names, problem = e.call(path, body)
				if problem == nil {
					namesLen = uintptr(len(names))
					response = append([]byte(names), out...)
				}
			}
			if problem != nil {
				code = uintptr(status.Code(problem))
				if fault, ok := problem.(*clientFault); ok {
					response = []byte(fault.fields)
					namesLen = uintptr(len(response))
				}
				log.Printf("NX %s failed: %v", path, problem)
			}
		}()
	}
}

func prepareProfile(u *store.UserState, h *runtime.Holder, now int64) {
	// Auth is served by OnePlayer in C++. Apply Bunker's sign-in repairs
	// before the first full projection, without writing on boot.

	store.UpgradeTimeKeys(u, now)
	store.CorrectFutureTimers(u, now)
	store.RepairOnSignIn(u)
	if c := h.Get().Campaign; c != nil {
		c.RegisterComeback(u, now)
		if u.ComebackCampaign.ComebackDatetime == now {
			u.Login.LastComebackLoginDatetime = now
		}
	}
	store.CombineAllPieces(u)
}
