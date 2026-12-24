#include "alert_manager.h"

namespace AlertManager {

static bool          s_active = false;
static unsigned long s_startMs = 0;
static unsigned long s_durationMs = 0;
static LampState     s_saved;

void begin(LampState& state, unsigned long nowMs, unsigned long durationMs) {
  // Deux alertes qui se suivent : on garde l'état d'avant la première
  if (!s_active) s_saved = state;
  s_active = true;
  s_startMs = nowMs;
  s_durationMs = durationMs > 0 ? durationMs : DEFAULT_DURATION_MS;
}

bool end(LampState& state) {
  if (!s_active) return false;
  s_active = false;

  // Champs qui ne dépendent pas de l'alerte : on garde leur valeur actuelle
  s_saved.currentR = state.currentR;
  s_saved.currentG = state.currentG;
  s_saved.currentB = state.currentB;
  s_saved.hasPendingCommand  = state.hasPendingCommand;
  s_saved.pendingStartTimeMs = state.pendingStartTimeMs;
  s_saved.pendingPayload     = state.pendingPayload;
  s_saved.isSpotifySyncActive     = state.isSpotifySyncActive;
  s_saved.spotifyBeatsCount       = state.spotifyBeatsCount;
  s_saved.currentSpotifyBeatIndex = state.currentSpotifyBeatIndex;
  memcpy(s_saved.spotifyBeats, state.spotifyBeats, sizeof(state.spotifyBeats));
  s_saved.lastPendingPublishTime = state.lastPendingPublishTime;

  state = s_saved;
  state.pendingStatePublish = true;
  return true;
}

bool update(LampState& state, unsigned long nowMs) {
  if (!s_active || nowMs - s_startMs < s_durationMs) return false;
  return end(state);
}

} // namespace AlertManager
