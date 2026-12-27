#include <Arduino.h>
#include <ArduinoLog.h>
#include <app_logger.h>
#include <bl.h>
#include <display.h>
#include <display_session.h>
#include <globals.h>
#include <outage_policy.h>
#include <request_handling.h>
#include <setup_session.h>
#include <sleep_session.h>
#include <status_screens.h>
#include <trmnl_log.h>
#include <wake_init.h>
#include <wifi_session.h>
void frameInit(void);

#ifdef BOARD_TRMNL_X
#include <WifiCaptive.h>
#include <panel_power_check.h>
#include <touchbar_actions.h>
#endif
#if defined(TRMNL_TOUCH_ALTERNATE_VIEW) || defined(TRMNL_X_PANEL_RECOVERY)
#include "displayed_image.h"
#endif

// Fetches the screen from /api/display, shows it (or the error), then handles what the response asks for
static void showScreen(bool should_show_error_now) {
  https_request_err_e request_result = downloadAndShow(battery_voltage);
#ifdef TRMNL_TOUCH_ALTERNATE_VIEW
  touchbar_finish_view_request();
#endif
#ifdef TRMNL_X_PANEL_RECOVERY
  // A failed offline restore also invalidates the ordinary frame.
  if (panel_failed_this_wake() && (request_result == HTTPS_SUCCESS || request_result == HTTPS_NO_ERR))
    request_result = HTTPS_DISPLAY_FAILED;
#endif
#ifdef TRMNL_LOCAL_SERVER
  // Covers terminal failures before a warning or retry sleep. A screen wipe has already refetched.
  wifiSessionFinishTransfer();
#endif
  Log.info("%s [%d]: request result - %s\r\n", __FILE__, __LINE__, https_request_err_str(request_result));
  if (outage::localDisplay)
    refreshInterval.finishLocalRequest(request_result == HTTPS_SUCCESS || request_result == HTTPS_NO_ERR);
  if (!outage::localDisplay) showImageTooBigIfNeeded(request_result);
  applyRetryPolicy(request_result, should_show_error_now); // may sleep
  if (outage::localDisplay) showImageTooBigIfNeeded(request_result);
  submitStoredLogs();
  showFriendlyIdIfUnregistered(request_result);
  resetIfRequested(request_result);
#if !defined(TRMNL_X_PANEL_RECOVERY) || !defined(TRMNL_OTA_RELEASE)
  updateFirmwareIfDue();
#endif
  showRequestResult(request_result);
}

/**
 * @brief Function to init business logic module
 * @param none
 * @return none
 */
void bl_init(void) {
  uint32_t init_time = bootEarly();
#ifdef BOARD_TRMNL_FRAME
  frameInit();
#endif // BOARD_TRMNL_FRAME
  wifiSessionInit();
  initPeripherals();
  WakeContext wake = readWakeContext();
  openPreferences();
  startBoardHardware(wake, init_time);
  bool show_wake_logo = wake.reason != ESP_SLEEP_WAKEUP_TIMER;
#ifdef TRMNL_TOUCH_ALTERNATE_VIEW
  if (stay_awake_for_touchbar) show_wake_logo = false;
#endif
#ifdef TRMNL_X_PANEL_RECOVERY
  // On a configured device the first panel startup belongs to the current
  // image or signed update. A slow logo must not hold up the first check-in.
  const bool configured = WifiCaptivePortal.isSaved() && preferences.isKey(PREFERENCES_API_KEY) &&
                          preferences.isKey(PREFERENCES_FRIENDLY_ID);
  if (configured && show_wake_logo) {
    DisplayedImage::cover();
    need_to_refresh_display = 1;
    show_wake_logo = false;
  }
#endif
  if (show_wake_logo) showWakeLogo();
  logVersions();
#ifdef BOARD_TRMNL_X
  // Warehouse and returns: power on or reset the X near this network (by default the OG QA's
  // network). Not after a software restart, such as the one after every update.
  if (esp_reset_reason() == ESP_RST_POWERON &&
#ifdef TRMNL_X_PANEL_RECOVERY
      !configured &&
#endif
      findNetwork(QA_NETWORK_SSID)) {
    checkPanelPower();
    goToSleep();
  }
#endif

  wifiSessionConnect(wake.showErrorsNow);
  updateTimeSinceSleep();
  ensureDeviceSetUp(); // may sleep
#if TRMNL_LOG_UPLOADS
  submitStoredLogs();
  log_retry = true;
#endif

  // OTA checking, image checking and drawing
  showScreen(wake.showErrorsNow);
#ifdef TRMNL_TOUCH_ALTERNATE_VIEW
  // Coalesce any missed timer wake into one normal refresh. Quiet retries
  // leave the restored image in place if the network has failed.
  if (alternateView.returning()) showScreen(!DisplayedImage::exists());
#elif defined(BOARD_TRMNL_X)
  touchbar_stay_awake([] { showScreen(true); });
#endif

  // display go to sleep
  Log_info("%s [%d]: BL done, going to sleep...", __FILE__, __LINE__);
  finishDisplayAndSleep();
} /* bl_init() */

/**
 * @brief Function to process business logic module
 * @param none
 * @return none
 */
void bl_process(void) {}
