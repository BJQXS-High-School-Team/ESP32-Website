#pragma once

#include "NativeText.h"

// Sign in, and the first boot that creates the account in the first place.
//
// One template serves both: the server says which mode it is, the mode goes into
// <body data-mode> once, and CSS hides the fields that mode does not have while
// the script reads that attribute to pick the endpoint. Two rendered copies would
// be two things to keep in step, and the one nobody looks at would rot.
//
// The password only ever travels from this form to the board. A rejected attempt
// is a sentence in the banner, not a page reload, so the name the visitor typed is
// still there when they fix the password.
namespace LoginPage {

// `message` may be empty (then there is no banner at all). `firstBoot` true picks
// the account-creation form: no account exists yet, so whatever is created here is
// the administrator and there is nothing to recover a forgotten one with.
String html(const String& apIp, bool firstBoot, const String& message);

// One line of inline SVG for the app grid on /.
const char* icon();

}  // namespace LoginPage
