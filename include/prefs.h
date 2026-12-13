/* SPDX-License-Identifier: MIT
 * osrsnx: SharedPreferences.
 */
#pragma once
#include <stdbool.h>

void prefs_init(const char* path);
int prefs_get_int(const char* key, int def);
bool prefs_get_bool(const char* key, bool def);
/// A malloc'd copy of the value (or of def); NULL when def is NULL and the key is unset.
char* prefs_get_string(const char* key, const char* def);
void prefs_set_int(const char* key, int v);
void prefs_set_bool(const char* key, bool v);
void prefs_set_string(const char* key, const char* v);
bool prefs_remove(const char* key);
