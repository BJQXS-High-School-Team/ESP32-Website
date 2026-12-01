#pragma once

#include <Arduino.h>

#include "PsramString.h"

// Pictures the browser hands over for one AI turn. The page downsizes them in a
// canvas first (a phone screenshot is several megabytes - far more than this
// board's uplink can push upstream before the provider times out), so what
// arrives here is a small JPEG. It lives in PSRAM, is owned by the board, and a
// new upload replaces the old one: one picture per question is the whole point.
namespace ImageStore {

void begin();

// Raw body of a POST /api/image. Returns an id ("img1") or "" when it is too big
// or PSRAM said no, with `err` filled in.
bool put(const uint8_t* data, size_t len, const char* mime, String& id, String& err);

// The bytes, plus what the provider needs to label them.
const uint8_t* data();
size_t length();
const char* mime();
bool present();
void clear();

// "data:image/jpeg;base64,<...>" for an OpenAI-style image_url part. Built on
// demand into a PSRAM buffer - the stored JPEG is never base64'd twice.
bool appendDataUrl(PsramString& out);

}  // namespace ImageStore
