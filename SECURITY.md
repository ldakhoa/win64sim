# Reporting security issues

Win64Sim is an experimental development tool for trusted, source-built test
programs. The host runs with the caller's privileges. A translated guest, a
separate process and an isolated device directory provide no security sandbox.
Use a disposable test environment without personal data or credentials.
Treat bundles, dylibs, build scripts and pull request artifacts as executable code.

## Report privately

On GitHub, open **Security → Advisories → Report a vulnerability** if the
repository offers that option. See [GitHub's private reporting instructions](https://docs.github.com/en/code-security/security-advisories/guidance-on-reporting-and-writing-information-about-vulnerabilities/privately-reporting-a-security-vulnerability).
If the button is unavailable, contact a maintainer through an existing private
channel or open an issue that only requests a private reporting channel.
Wait for a private reply before sharing technical details.

Give the affected revision, host platform, expected behavior and a short
description of the impact. Remove sensitive values and local paths.
Never post credentials, Apple software, a real device capture or process
memory in public.

Development targets the current main branch. There is no stable maintenance
series or guarantee of a response time.
