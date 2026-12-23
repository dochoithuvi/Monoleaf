#pragma once

/**
 * @file touch_lock.h
 * @brief Monoleaf touch lock: ignore touches on the screen while the cover keys
 *        (Home / Previous / Next) and the hardware buttons keep working.
 *
 * Turned on from Quick Control. Hold the Home key to turn it off. The lock is kept
 * in RAM only, so a restart always comes back with touch enabled.
 */

/** @brief Turn the lock on or off; shows a short notice. Safe from any task. */
void TouchLockSet(bool locked);
/** @brief Whether screen touches are currently ignored. */
bool TouchLockIsOn();
