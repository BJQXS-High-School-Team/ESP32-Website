#pragma once

#include "NativeText.h"

#include "auth_core.h"

class CaptureLog;

// Users, sessions and quotas on top of protocol/auth_core.
//
// The split is the same one the scheduler and the storage engine use: the rules
// live in a pure C file that a host test can drive case by case, and this file
// supplies the three things the core deliberately does not have — randomness,
// a place to persist the user table, and a clock.
//
// The API key is not visible from here by construction. Nothing in this file
// can read AiKey or AiProvider, so no response built by this layer is able to
// leak one; that property is checked by the grep in the commit message rather
// than by a runtime filter that someone could later forget to call.
namespace UserService {

// Returns false when there is no filesystem: the portal then runs in
// "no accounts" mode rather than pretending a login happened.
bool begin(CaptureLog* log);

bool ready();

// True while no account exists. The portal uses it to serve the create-admin
// form on /login instead of the sign-in form, which is what lets the device ship
// without a default password.
bool needsSetup();

bool createFirstAdmin(const String& name, const String& pass, char* why, size_t why_cap);

bool login(const String& name, const String& pass, String* token, char* why, size_t why_cap);
bool logout(const String& token);

// Resolves a cookie token. Returns the user index, or -1 with `why` set.
int check(const String& token, char* why, size_t why_cap);

// Admin-only mutations. Each persists the table before returning.
bool addUser(const String& name, const String& pass, bool admin, char* why, size_t why_cap);
bool removeUser(const String& name, char* why, size_t why_cap);
bool setPassword(const String& name, const String& pass, char* why, size_t why_cap);

auth_role_t role(int user);
String nameOf(int user);
bool copyAccountSalt(int user, char (&out)[AUTH_SALT_HEX + 1]);
String userNameAt(int index);
int count();
int indexOf(const String& name);

// JSON for the config page: names, roles, today's usage. Never salts or hashes.
String usersJson();
String auditJson();

// Session sweep and day rollover. Called from the monitor sampler, i.e. once a
// second, which is far more often than either needs.
void tick();

// Run accounting, called from the task that actually runs the model. That task
// is not the HTTP task that accepted the request, so AiServer/AgentServer copy
// the identity onto it before starting: these three read it from there.
//   beginRun()  refuses when today's budget is spent or the account already has
//               its maximum runs in flight, and reserves the slot when it does
//               not; returns false with `why` filled.
//   endRun()    returns the slot whether the run finished, failed or timed out.
//   chargeRun() books the output character count against the daily budget.
bool beginRun(char* why, size_t why_cap);
void endRun();
void chargeRun(uint32_t out_chars);

// What today's money budget has left, in thousandths of a yuan. Returns
// 0xFFFFFFFF when the account has no money budget at all (the ledger's own
// answer for "there is nothing to run out of"), so a caller can compare
// "remaining < price" without special-casing that account.
//
// This exists because spending is booked at the end of a run: a ten-step
// agent run can otherwise cost a whole day's allowance between two
// bookkeeping moments, and the only place that shows up is the *next*
// request being refused. A long run has to be able to ask between steps.
uint32_t remainingCostMilli();

// Sets today's ceilings for one account. `tokens` of 0 is refused (it would lock
// the account out for good, which nothing on any page can undo), while `milli`
// of 0 means "no money budget" — the distinction the core draws, kept here so a
// caller cannot accidentally hand a user an unusable account.
bool setBudget(const String& name, uint32_t tokens, uint32_t milli, char* why, size_t why_cap);

const auth_t* core();
auth_t* mutableCore();

// Token for the current request, so a run started from an authenticated page can
// reserve its concurrency slot against that session.
String currentToken();
void setCurrentToken(const String& token);

// User index of the request being served, or -1. Both of these are per-task
// rather than global: the plain and TLS portals serve concurrently.
int currentUser();
void setCurrentUser(int user);

// 2020-01-01-based day number for the quota window, so it rolls over at a fixed
// boundary rather than "24 h after a boot that may have been interrupted".
uint32_t dayBucket();

}  // namespace UserService
