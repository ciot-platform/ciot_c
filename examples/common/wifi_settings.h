/**
 * @file wifi_settings.h
 * @brief Wi-Fi station settings shared by the examples.
 *
 * Do not write real network settings here. Copy wifi_settings.local.example.h to
 * wifi_settings.local.h, which Git ignores, and edit the copy. Without that file the
 * examples build with the placeholders below and do not join any network.
 */

#ifndef __EXAMPLES_WIFI_SETTINGS__H__
#define __EXAMPLES_WIFI_SETTINGS__H__

#if __has_include("wifi_settings.local.h")
#include "wifi_settings.local.h"
#endif

#ifndef EXAMPLE_WIFI_STA_SSID
#define EXAMPLE_WIFI_STA_SSID "your-ssid"
#endif

#ifndef EXAMPLE_WIFI_STA_PASSWORD
#define EXAMPLE_WIFI_STA_PASSWORD "your-password"
#endif

#endif  //!__EXAMPLES_WIFI_SETTINGS__H__
