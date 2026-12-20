#pragma once

#include "NativeText.h"

#include "PsramString.h"

// Pictures the browser hands over for one AI turn. The page downsizes each one
// in a canvas first (a phone screenshot is several megabytes - far more than
// this board's uplink can push upstream before the provider times out), so what
// arrives here is a small JPEG. They live in PSRAM, are owned by the board, and
// up to IMAGE_MAX_COUNT of them coexist: one picture per question stopped being
// the point the moment a screenshot and a photo made the same question better.
//
// Slots are sparse and keep their id for life ("img1".."imgN"): the page shows a
// thumbnail per upload and can drop the third one without renumbering the rest,
// so a stale id is the only way a DELETE can land on the wrong picture.
namespace ImageStore {

void begin();

// Drops every slot.
void clear();

size_t count();
bool present();

// Adds one more picture. `id` comes back as "img<slot+1>"; `err` is set when the
// store is full, the bytes are not a JPEG/PNG, or PSRAM said no.
bool put(const uint8_t* data, size_t len, const char* mime, String& id, String& err);

// Drops one slot. Accepts "img2", "2" or a bare index; false when it is empty.
bool drop(const String& id);

// What that id holds ("image/jpeg" when the id is unknown), for the upload reply.
const char* mimeOf(const String& id);

// One slot, in id order, for the preview list and the size logs.
const uint8_t* dataAt(size_t i);
size_t lengthAt(size_t i);
const char* mimeAt(size_t i);
// Total bytes across every slot (the wipe log wants one number).
size_t bytes();

// "data:image/jpeg;base64,<...>" for the first picture. Kept for the single
// image callers; multi-image turns use appendParts().
bool appendDataUrl(PsramString& out);

// The whole multimodal content array for a user turn: a text part plus one
// image_url part per slot. Built straight into `out` (PSRAM), so the JPEGs are
// never base64'd twice.
bool appendParts(PsramString& out, const char* text, size_t textLen);

}  // namespace ImageStore
