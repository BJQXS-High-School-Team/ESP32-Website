"""Passwords, device tokens and key validation.

Two different secrets with two different lifetimes:

  * an account password is proved once, by a human, and never travels again --
    it is stored as PBKDF2-SHA256 with a per-account salt;
  * a device token is proved on every request by a board that has no keyboard
    and cannot be asked to re-type anything -- so it is long-lived, one per
    device, revocable on its own, and stored only as a hash.

The board never holds the account password: it holds a token it was given when
the user typed the password into the portal's setup page once. Revoking one
device must not log the others out, which is only possible if the tokens are
per-device rather than per-account.
"""

import hashlib
import hmac
import os
import secrets

PBKDF2_ROUNDS = 120000
TOKEN_BYTES = 24          # 48 hex chars, 192 bits of randomness
MIN_PASSWORD = 8


def hash_password(password, salt=None):
    salt = salt or secrets.token_hex(16)
    digest = hashlib.pbkdf2_hmac('sha256', password.encode('utf-8'),
                                 salt.encode('ascii'), PBKDF2_ROUNDS)
    return salt, digest.hex()


def verify_password(password, salt, expected_hex):
    _, digest = hash_password(password, salt)
    return hmac.compare_digest(digest, expected_hex)


def new_token():
    """Returns (token, token_hash). The token is shown once and not stored."""
    token = secrets.token_hex(TOKEN_BYTES)
    return token, token_hash(token)


def token_hash(token):
    return hashlib.sha256(token.encode('utf-8')).hexdigest()


def password_ok(password):
    """A password rule short enough to be obeyed: length is the only thing that
    actually helps, and a board owner typing a 40-character password into a
    phone is a password written on a sticky note."""
    return isinstance(password, str) and len(password) >= MIN_PASSWORD


def key_ok(key):
    """Mirror of the board's storage-name rule (protocol/storage_core.c).

    Deliberately accepts the same characters: a name the board can persist must
    be a name the cloud can hold, or "sync everything" silently drops things.
    """
    from db import KEY_MAX
    if not isinstance(key, str):
        return False
    if not key or len(key) > KEY_MAX:
        return False
    if key[0] in './':
        return False
    if '..' in key:
        return False
    for ch in key:
        if not (32 < ord(ch) < 127):
            return False
        if ch in '/\\ *':
            return False
    return True


def account_name_ok(name):
    if not isinstance(name, str):
        return False
    if not 1 <= len(name) <= 32:
        return False
    for ch in name:
        if not (ch.isalnum() or ch in '._-@'):
            return False
    return True
