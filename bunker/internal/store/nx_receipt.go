package store

// NXReceipt belongs to the same gob frame as the grant. Payload is immutable,
// contains no request or battle recording and is never projected to the client.
// A later state change retires the old delta, not the result of the operation.
type NXReceipt struct {
	Path         string
	ResponseType string
	Digest       [32]byte
	Payload      string
	Names        string
	Stale        bool
	Omitted      bool
}
