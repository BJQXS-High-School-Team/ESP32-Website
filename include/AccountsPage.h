#pragma once

#include "NativeText.h"

// The accounts page served at /accounts (GOAL.md 16). Admins get a list of who
// exists, what they have spent today, and the audit tail; everyone else never
// sees this URL because the portal refuses it before the handler runs.
//
// The page itself holds no state: it renders from /api/users and /api/audit on
// every load and after every mutation. Two sources of truth for "who exists"
// would eventually disagree, and the one on the board is the one that can
// authenticate anybody.
namespace AccountsPage {

String html(const String& apIp, const String& me);

}  // namespace AccountsPage
