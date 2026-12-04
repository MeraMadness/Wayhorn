/* mailauth: Google sign-in (OAuth2 for installed apps, PKCE, loopback redirect) for Wayhorn Mail.
 * The client id/secret come from ~/.config/vista-shell/mail-google.json; the refresh token lives in the keyring (libsecret). */
#ifndef MAILAUTH_H
#define MAILAUTH_H
#include <stdbool.h>
#include <stddef.h>

/* opens the browser, waits for the answer, stores the refresh token; email_out receives the account's address */
bool ma_google_login(char *email_out, size_t n, char *err, size_t en);
/* a fresh access token for this account (refreshes it when needed); false when the account must sign in again */
bool ma_google_token(const char *email, char *token, size_t n, char *err, size_t en);
/* accounts saved by ma_google_login: fills out[] and returns how many */
int ma_accounts(char out[][160], int max);
void ma_forget(const char *email);
#endif
