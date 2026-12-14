# Soma SQLite

A named database is a persistent coordinator-owned block volume. For each SQL statement Agora boots the Soma service in a Solo5 HVT guest with two block devices, the database and a request. The guest embeds SQLite and has no network interface. Threads use their authenticated Agora inbox. Market participants use their existing authenticated workspace channel.

## Build

From this directory run `scripts/build`. It uses the Soma compiler on PATH, the Kykeon opam cross-compilation switch, and the sibling kykeon and solo5-mac checkouts. The first build downloads the pinned SQLite amalgamation and verifies its SHA3-256 digest. The output is `_build/database.hvt`. The current target is AArch64. To select the C compiler expected by an installed Solo5 toolchain, set `SOMA_SQLITE_CC`. The coordinator needs a compatible `solo5-hvt` tender (override with `SOMA_SQLITE_HVT`). Agora resolves this project beside its own checkout or via `SOMA_SQLITE_DIR`.

## Access

Run these commands in the thread holding the coordinator's orchestrator lease. The thread and market must already exist.

```sh
agora db create notes
agora db grant notes --thread writer --access read-write
agora db grant notes --market research --access read-only
agora db grants notes
```

From the writer thread, then from any participant in the research market, respectively:

```sh
agora db query notes 'CREATE TABLE entries (body TEXT)'
agora db query notes "INSERT INTO entries VALUES ('first observation')"
```

```sh
agora db query notes 'SELECT body FROM entries'
# {"columns": ["body"], "rows": [["first observation"]]}
```

Run `agora db revoke notes --market research` or `agora db revoke notes --thread writer` in the orchestrator. Granting again updates the access mode. Grants apply to that run's identity across stops and starts. Recreating a thread or market under the same name requires a fresh grant. A market grant includes every authenticated participant in that incarnation. The orchestrator also needs a data grant to query.

## Storage and execution

Volumes and grants live under `$AGORA_HOME/databases/NAME`. The database has its own lifetime across thread and market teardown. Agora serializes access per database. A writer runs against a private candidate volume. The host publishes it by atomic rename after guest success and syncs it before acknowledging. A failed statement or guest leaves the previous volume available. If a client loses a response after publication, it should check the database before retrying a write.

Each call accepts one statement up to 64 KiB. The database image holds 8 MiB of SQLite pages. Each guest has 96 MiB of RAM, a 15-second execution limit and a 256 KiB encoded result budget. Use bounded queries. Grants cover a whole database. Attachments, explicit transaction control and PRAGMAs are restricted. Read-only access is enforced inside SQLite. Rows use JSON scalars, with hex objects for blobs and non-UTF-8 text.

## Verification

After building Agora and the guest, run `python3 ../agora/test/databases.py` for an isolated test using real Kykeon thread and market guests on a coordinator with working vmnet. Run `python3 ../agora/test/database_storage.py` for volume, recovery and grant lifecycle tests.
