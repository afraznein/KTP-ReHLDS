#include "precompiled.h"
#include "rehlds_tests_shared.h"
#include "cppunitlite/TestHarness.h"

// Never a real password: these are made-up values.
static const char *const LIVE_PW = "FakeLivePw42";

static void ktp_redact(const char *packet, const char *livePw, char *out, int outSize)
{
	SV_KtpRedactRconLine(packet, livePw, out, outSize);
}

#define REDACTS_TO(packet, livePw, expected) do { \
	char out[2048]; \
	ktp_redact(packet, livePw, out, sizeof(out)); \
	ZSTR_EQUAL(packet, expected, out); \
} while (0)

TEST(QuotedPasswordIsReplaced, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 \"FakeLivePw42\" status", LIVE_PW, "rcon 12345 <rcon_password> status");
}

TEST(UnquotedPasswordIsReplaced, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 FakeLivePw42 status", LIVE_PW, "rcon 12345 <rcon_password> status");
}

TEST(ExtraWhitespaceKeepsTheCommand, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon   12345 \t  \"FakeLivePw42\"    changelevel  dod_anzio", LIVE_PW,
		"rcon   12345 <rcon_password>    changelevel  dod_anzio");
	REDACTS_TO("rcon 12345 FakeLivePw42 status\n", LIVE_PW, "rcon 12345 <rcon_password> status\n");
}

TEST(WrongPasswordIsReplacedToo, KtpRconRedact, 1000)
{
	// A near miss is most of the password.
	REDACTS_TO("rcon 12345 \"FakeLivePw4\" status", LIVE_PW, "rcon 12345 <rcon_password> status");
	REDACTS_TO("rcon 12345 \"\" status", LIVE_PW, "rcon 12345 <rcon_password> status");
}

TEST(PasswordWithPunctuationGoesWhole, KtpRconRedact, 1000)
{
	// The parser splits "Fake:Pw" at the colon; the log must not keep ":Pw".
	REDACTS_TO("rcon 12345 Fake:Pw status", LIVE_PW, "rcon 12345 <rcon_password> status");
}

TEST(LivePasswordInsideAnotherTokenIsScrubbed, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 FakeLivePw42 say xFakeLivePw42x", LIVE_PW,
		"rcon 12345 <rcon_password> say x<rcon_password>x");
}

TEST(WrongPasswordInsideAnotherTokenIsKept, KtpRconRedact, 1000)
{
	// A wrong guess is matched as a whole token only, so a short one cannot eat the command.
	REDACTS_TO("rcon 12345 stat status", LIVE_PW, "rcon 12345 <rcon_password> status");
	REDACTS_TO("rcon 12345 stat say stat", LIVE_PW, "rcon 12345 <rcon_password> say <rcon_password>");
}

TEST(EmptyLivePassword, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 \"guess\" status", "", "rcon 12345 <rcon_password> status");
	REDACTS_TO("rcon 12345 guess status", NULL, "rcon 12345 <rcon_password> status");
}

TEST(NewPasswordBeingSetIsReplaced, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 FakeLivePw42 rcon_password FakeNewPw7", LIVE_PW,
		"rcon 12345 <rcon_password> rcon_password <rcon_password>");
	REDACTS_TO("rcon 12345 FakeLivePw42 RCON_PASSWORD \"Fake New Pw\"", LIVE_PW,
		"rcon 12345 <rcon_password> RCON_PASSWORD <rcon_password>");
	REDACTS_TO("rcon 12345 FakeLivePw42 echo hi; rcon_password FakeNewPw7; status", LIVE_PW,
		"rcon 12345 <rcon_password> echo hi; rcon_password <rcon_password>; status");
	REDACTS_TO("rcon 12345 FakeLivePw42 amx_cvar rcon_password FakeNewPw7", LIVE_PW,
		"rcon 12345 <rcon_password> amx_cvar rcon_password <rcon_password>");
	REDACTS_TO("rcon 12345 FakeLivePw42 \"rcon_password FakeNewPw7\"", LIVE_PW,
		"rcon 12345 <rcon_password> \"rcon_password <rcon_password>\"");
}

TEST(PasswordQueryAndLookalikesAreKept, KtpRconRedact, 1000)
{
	REDACTS_TO("rcon 12345 FakeLivePw42 rcon_password", LIVE_PW, "rcon 12345 <rcon_password> rcon_password");
	REDACTS_TO("rcon 12345 FakeLivePw42 my_rcon_password_note x", LIVE_PW,
		"rcon 12345 <rcon_password> my_rcon_password_note x");
}

TEST(MissingChallengeIsReplaced, KtpRconRedact, 1000)
{
	// A client that skips the challenge puts its password where the challenge goes.
	REDACTS_TO("rcon \"FakeLivePw4\" status", LIVE_PW, "rcon <rcon_password> <rcon_password>");
	REDACTS_TO("rcon -77 FakeLivePw42 status", LIVE_PW, "rcon -77 <rcon_password> status");
}

TEST(MalformedPacketsDoNotBreak, KtpRconRedact, 1000)
{
	REDACTS_TO("", LIVE_PW, "");
	REDACTS_TO("rcon", LIVE_PW, "rcon");
	REDACTS_TO("rcon 12345", LIVE_PW, "rcon 12345");
	REDACTS_TO("rcon 12345 \"FakeLivePw42", LIVE_PW, "rcon 12345 <rcon_password>");
	REDACTS_TO("rcon 12345 FakeLivePw42 say \"unterminated", LIVE_PW,
		"rcon 12345 <rcon_password> say \"unterminated");
}

TEST(OutputIsBoundedAndTerminated, KtpRconRedact, 1000)
{
	char out[24];
	ktp_redact("rcon 12345 FakeLivePw42 say FakeLivePw42 FakeLivePw42", LIVE_PW, out, sizeof(out));
	LONGS_EQUAL("fills the buffer", (int)sizeof(out) - 1, (int)Q_strlen(out));
	CHECK("no password in a truncated line", Q_strstr(out, "FakeLivePw") == NULL);
}

TEST(ScrubReplacesEveryOccurrence, KtpRconRedact, 1000)
{
	char out[256];
	SV_KtpScrubSecret("\"rcon_password\" is \"FakeLivePw42\"\n", LIVE_PW, out, sizeof(out));
	ZSTR_EQUAL("cvar query", "\"rcon_password\" is \"<rcon_password>\"\n", out);

	SV_KtpScrubSecret("FakeLivePw42FakeLivePw42", LIVE_PW, out, sizeof(out));
	ZSTR_EQUAL("adjacent", "<rcon_password><rcon_password>", out);

	SV_KtpScrubSecret("FakeLivePw4 is not it", LIVE_PW, out, sizeof(out));
	ZSTR_EQUAL("a prefix is not the password", "FakeLivePw4 is not it", out);

	SV_KtpScrubSecret("nothing to do", "", out, sizeof(out));
	ZSTR_EQUAL("empty secret", "nothing to do", out);
}
