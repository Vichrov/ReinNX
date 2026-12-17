package service

import (
	"bytes"
	"encoding/json"
	"io"
	"net/http"
	"strconv"
	"strings"
)

// Dispatch only the local, data-driven endpoints from mobile/server.go and
// octo.go. Missing optional notices or frontend packages stay unavailable.
func ServeNXWeb(w http.ResponseWriter, r *http.Request, owner int64) {
	path := r.URL.Path
	if IsPanelMissionPath(path) {
		if panelAPIPath.MatchString(path) {
			var payload panelRequest
			data, err := io.ReadAll(r.Body)
			if err != nil || json.Unmarshal(data, &payload) != nil || payload.CommonRequest.UserIdString != strconv.FormatInt(owner, 10) {
				http.Error(w, "invalid panel user", http.StatusBadRequest)
				return
			}
			r.Body = io.NopCloser(bytes.NewReader(data))
		} else if r.Method == http.MethodPost && r.URL.Query().Get("userId") != strconv.FormatInt(owner, 10) {
			http.Error(w, "invalid panel user", http.StatusForbidden)
			return
		}
		ServePanelMission(w, r)
		return
	}
	if r.Method == http.MethodGet {
		switch {
		case strings.Contains(path, "/gacha-rate"):
			serveGachaRatePage(w, r)
			return
		case strings.Contains(path, "/gacha/box"):
			serveGachaBoxPage(w, r)
			return
		case strings.Contains(path, "/gacha-detail"):
			serveGachaDetailsPage(w, r)
			return
		}
	}
	http.NotFound(w, r)
}
