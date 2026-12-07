# SpanCOM OPC Tunneler

Carries OPC Classic traffic (DA 2.05a and 3.0 in Release 1; HDA, A&E and DA 1.0a in Release 2) between two Windows computers without DCOM on the network. One small native service runs beside the OPC client and one beside the OPC server; between them is one encrypted TCP connection on one port.

**Status:** Phase 0 (set-up and trials). Both builds work; TLS and COM trials pass on the build laptop; lab runs on the legacy systems pending. Nothing usable yet.

Build and test both variants (Visual Studio 2026 Build Tools with the v141 and v145 tool-sets): `build.cmd`

- Specification: [`docs/spec/`](docs/spec/)
- Current position: [`docs/PROGRESS.md`](docs/PROGRESS.md)
- Rules for development sessions: [`CLAUDE.md`](CLAUDE.md)
