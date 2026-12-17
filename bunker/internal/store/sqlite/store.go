package sqlite

import (
	"database/sql"
	"sync/atomic"
	"time"

	"lunar-tear/server/internal/store"
)

type SQLiteStore struct {
	db          *sql.DB
	clock       store.Clock
	collections atomic.Pointer[collectionSnapshot]
}

var (
	_ store.UserRepository    = (*SQLiteStore)(nil)
	_ store.SessionRepository = (*SQLiteStore)(nil)
)

func New(db *sql.DB, clock store.Clock) *SQLiteStore {
	if clock == nil {
		clock = time.Now
	}
	return &SQLiteStore{db: db, clock: clock}
}
