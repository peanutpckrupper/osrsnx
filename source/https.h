/* SPDX-License-Identifier: MIT */
#pragma once
/// method url [content_type body] -> 0 with *out_body (malloc'd) and the
/// HTTP status, or -1 (logged).
int https_request(const char* method, const char* url, const char* content_type, const char* body, char** out_body,
                  int* out_status);
/// The same with extra header lines ("Name: value\r\n" each), or NULL.
int https_request_h(const char* method, const char* url, const char* headers, const char* content_type,
                    const char* body, char** out_body, int* out_status);
/// "key": 123 from JSON as text, malloc'd, or NULL.
char* json_number(const char* json, const char* key);
/// "key":"value" from JSON, unescaped and malloc'd, or NULL.
char* json_string(const char* json, const char* key);
void https_init(void);
