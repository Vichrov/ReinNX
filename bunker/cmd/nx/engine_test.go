package main

import (
	"errors"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/status"
	"lunar-tear/server/internal/masterdata/memorydb"
	"lunar-tear/server/internal/model"
	"lunar-tear/server/internal/runtime"
	"lunar-tear/server/internal/store"
	"os"
	"reflect"
	"strings"
	"testing"
)

func TestCatalog(t *testing.T) {
	file := os.Getenv("REIN_TEST_MASTER")
	if file == "" {
		t.Skip("set REIN_TEST_MASTER to the fixture")
	}
	f, err := os.Open(file)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		t.Fatal(err)
	}
	if err = memorydb.InitSource(f, info.Size()); err != nil {
		t.Fatal(err)
	}
	h, err := runtime.NewEmbeddedHolder()
	if err != nil {
		t.Fatal(err)
	}
	db := &repo{u: *store.SeedUserState(1, "nx-local", 1700000000000, model.DefaultPlatform)}
	db.u.EnsureMaps()
	var snapshot []byte
	e := makeEngine(db, h, func(data []byte) error { snapshot = data; return nil })
	if len(e.api) != 174 {
		t.Fatal(len(e.api))
	}
	raw, err := os.ReadFile("../../test/routes.txt")
	if err != nil {
		t.Fatal(err)
	}
	paths := strings.Fields(string(raw))
	if len(paths) != 159 {
		t.Fatal(len(paths))
	}
	for _, p := range paths {
		if _, ok := e.api[p]; !ok {
			t.Fatal(p)
		}
		if _, _, err := e.call(p, []byte{0xff}); status.Code(err) != codes.InvalidArgument {
			t.Fatal(p, err)
		}
	}
	if len(snapshot) != 0 {
		t.Fatal("decode failure changed state")
	}
	t.Log("159 generated methods rejected malformed protobuf without committing")
	wave := "/apb.api.battle.BattleService/"
	if _, _, err = e.call(wave+"StartWave", nil); err != nil || !db.u.Battle.IsActive {
		t.Fatal(err)
	}
	if _, _, err = e.call(wave+"FinishWave", nil); err != nil || db.u.Battle.IsActive || db.u.Battle.FinishCount != 1 {
		t.Fatal(err)
	}
	saved, err := restore(snapshot, 1)
	if err != nil || saved.Battle.FinishCount != 1 {
		t.Fatal("snapshot", err)
	}
	if _, err = restore(snapshot, 2); err == nil {
		t.Fatal("owner mismatch")
	}
	if _, err = restore(snapshot[:len(snapshot)/2], 1); err == nil {
		t.Fatal("truncation")
	}
	if _, _, err = e.call("/apb.api.shop.ShopService/PurchaseGooglePlayStoreProduct", []byte{10, 1, 'X'}); status.Code(err) != codes.FailedPrecondition {
		t.Fatal("spurious confirmation", err)
	}
	prior := db.u
	e.save = func([]byte) error { return errors.New("disk full") }
	if _, _, err = e.call(wave+"StartWave", nil); err == nil || !reflect.DeepEqual(db.u, prior) {
		t.Fatal("rollback", err)
	}
	if _, _, err = e.call("/apb.api.gimmick.GimmickService/UpdateSequence", []byte{8, 7, 16, 12}); err == nil || !reflect.DeepEqual(db.u, prior) {
		t.Fatal("sequence rollback", err)
	}
}

// Empty protobufs are legal encodings, but often invalid gameplay. Each case
// starts with a fresh disposable profile. A rejection is recorded as such.
func TestDispatchMatrix(t *testing.T) {
	fpath := os.Getenv("REIN_TEST_MASTER")
	if fpath == "" {
		t.Skip("requires generated fixture")
	}
	f, err := os.Open(fpath)
	if err != nil {
		t.Fatal(err)
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil {
		t.Fatal(err)
	}
	if err = memorydb.InitSource(f, info.Size()); err != nil {
		t.Fatal(err)
	}
	h, err := runtime.NewEmbeddedHolder()
	if err != nil {
		t.Fatal(err)
	}
	raw, err := os.ReadFile("../../test/routes.txt")
	if err != nil {
		t.Fatal(err)
	}
	db := new(repo)
	commits := 0
	e := makeEngine(db, h, func(buf []byte) error { _, err := restore(buf, 1); commits++; return err })
	for _, path := range strings.Fields(string(raw)) {
		db.u = *store.SeedUserState(1, "nx-local", 1700000000000, model.DefaultPlatform)
		db.u.EnsureMaps()
		commits = 0
		result, _, err := e.call(path, nil)
		code := status.Code(err)
		t.Logf("RPC_TEST %s %s %d %d", path, code, len(result), commits)
		if code == codes.Unknown || code == codes.Internal || code == codes.Unimplemented || err != nil && commits != 0 {
			t.Errorf("%s unexpected %v", path, err)
		}
	}
}
