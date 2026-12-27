# MMKV dependency

Official Tencent/MMKV Core/cbridge at commit 007a393cd5e255e9aa68d6648f7179159bdf0f9d. Upstream: https://github.com/Tencent/MMKV/tree/007a393cd5e255e9aa68d6648f7179159bdf0f9d

Build with tools/build_mmkv.te using a clean checkout. The helper checks tracked and untracked Core/POSIX sources, builds with one job, validates the native library and writes a dependency receipt. Core/include is an upstream-generated ignored directory. No project-owned C/C++ wrapper is added.

LICENSE.TXT is the complete upstream notice, including its third-party component notices. Preserve it when distributing a bundled library. See [the build helper](../../tools/build_mmkv.te) and [distribution notices](../../THIRD_PARTY.md).
