package store

import (
	"log"

	"lunar-tear/server/internal/mods"
)

const StaminaRecoveryDivisor int64 = 180

func SettleStamina(user *UserState, maxStaminaMillis int32, nowMillis int64) {
	settleGauge(&user.Status.StaminaMilliValue, &user.Status.StaminaUpdateDatetime, maxStaminaMillis, StaminaRecoveryDivisor, nowMillis)
}

func ConsumeStamina(user *UserState, costUnits int32, maxStaminaMillis int32, nowMillis int64) {
	if mods.Get().StaminaFree { // Pod Programs > Mods
		log.Printf("[ConsumeStamina] cost=%d free (mod)", costUnits)
		return
	}
	consumeGauge(&user.Status.StaminaMilliValue, &user.Status.StaminaUpdateDatetime, costUnits, maxStaminaMillis, StaminaRecoveryDivisor, nowMillis)
	log.Printf("[ConsumeStamina] cost=%d -> remaining=%d", costUnits, user.Status.StaminaMilliValue)
}

func RecoverStamina(user *UserState, millis int32, maxStaminaMillis int32, nowMillis int64) {
	recoverGauge(&user.Status.StaminaMilliValue, &user.Status.StaminaUpdateDatetime, millis, maxStaminaMillis, StaminaRecoveryDivisor, nowMillis)
	log.Printf("[RecoverStamina] +%d -> total=%d", millis, user.Status.StaminaMilliValue)
}

func ReplenishStamina(user *UserState, maxStaminaMillis int32, nowMillis int64) {
	user.Status.StaminaMilliValue = maxStaminaMillis
	user.Status.StaminaUpdateDatetime = nowMillis
	log.Printf("[ReplenishStamina] set to %d", maxStaminaMillis)
}

// HasStamina reports whether the user has costUnits of stamina now, counting
// what has regenerated since the last update, without changing anything.
// With the free-stamina mod every cost is covered.
func HasStamina(user *UserState, costUnits int32, maxStaminaMillis int32, nowMillis int64) bool {
	if mods.Get().StaminaFree || costUnits <= 0 {
		return true
	}
	value, updated := user.Status.StaminaMilliValue, user.Status.StaminaUpdateDatetime
	settleGauge(&value, &updated, maxStaminaMillis, StaminaRecoveryDivisor, nowMillis)

	return int64(value) >= int64(costUnits)*int64(gaugeMilliPerUnit)
}
