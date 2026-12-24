#pragma once
#include "aube_types.h"

// Alertes temporaires (pluie, chaleur, hydratation...).
// begin() mémorise l'état de la lampe avant l'alerte, end() le rétablit.
// Une minuterie ou un lever de soleil en cours continue de s'écouler pendant
// l'alerte, car leurs repères de temps (millis) sont mémorisés tels quels.
namespace AlertManager {

static constexpr unsigned long DEFAULT_DURATION_MS = 60000UL;

void begin(LampState& state, unsigned long nowMs, unsigned long durationMs);

// Termine l'alerte en cours et rétablit l'état précédent. Sans effet sinon.
bool end(LampState& state);

// À appeler à chaque tour de boucle. Retourne true si l'alerte vient de finir.
bool update(LampState& state, unsigned long nowMs);

} // namespace AlertManager
