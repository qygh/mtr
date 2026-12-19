# Working on this fork

- Start with [Portability project status](docs/portability.md) for the branch, specifications, validation record, and remaining coverage.
- Use `qygh/mtr` for this fork's pushes. Never open a pull request targeting `traviscross/mtr` unless the user explicitly instructs you to do so.
- Keep user-supplied logs, IP addresses, and other private diagnostics out of commits, issues, and pull requests. Use loopback or synthetic test data in examples and fixtures.
- Prefer shared code and capability checks. Keep Win32 probe implementation in the Windows packet helper and Termux-specific build settings in packaging.
- Use [release engineering](docs/release.md) to reproduce the archives or prepare a new fork release. Test the matching frontend and helper. A successful socket option check alone does not prove that a kernel delivers intermediate hop addresses.
