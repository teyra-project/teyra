# Reporting a security issue

Use [GitHub private vulnerability reporting](https://github.com/teyra-project/teyra/security/advisories/new)
to contact the maintainers. If the **Report a vulnerability** button is unavailable,
open an issue titled **Private reporting channel requested** with no details.
Wait for the maintainers to arrange a private channel before sending a report.

Keep affected code, reproduction steps, logs and attachments out of public issues
and pull requests. Never send real credentials, private keys or personal data.

## What helps us reproduce the problem

- The release tag or commit, affected component and host or target platform.
- A minimal program or steps using synthetic data, plus expected and actual behavior.
- The impact and any conditions needed to trigger the problem.

The two most useful versions for triage are the latest Release Preview and
the current `main` branch. If you only tested an older build, include its tag.
A release preview can change before the first stable release.

## Scope

Reports about the compiler, generated code, language server, standard library,
native runtime, editor extension, build pipeline and installers are welcome.
For ordinary bugs, use the [issue tracker](https://github.com/teyra-project/teyra/issues).
