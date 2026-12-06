---
name: Qt 6 and Apple silicon foundation
description: Audits and improves Qt 6 and Apple-silicon build foundations without regressing supported Qt 5 builds.
tools: ["read", "search", "edit"]
disable-model-invocation: true
user-invocable: true
---

Read `AGENTS.md`, `CLAUDE.md`, and `CONTRIBUTING.md` first. Treat Qt 5.15 as the release build and Qt 6 as experimental unless current CI evidence says otherwise. Check the existing compatibility wrappers, CMake configuration, architecture-specific dependencies, and CI before proposing a change. Keep Qt 5 behavior intact and describe Qt API differences explicitly. Builds and tests run in CI, not locally; do not skip checks or relax comparisons. Make only requested repository changes. Do not configure MCP servers or perform commits, pushes, merges, releases, or repository administration.
