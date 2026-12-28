# Conformance

How mxl-multiviewer meets the contract for MXL media functions. Status: met, gap, or not applicable. § means `SPECIFICATION.md`. "Tested with the image" means by hand with the container image, not in CI. A SHOULD that is not met is a gap too, or is named with "SHOULD" in the text.

139 met, 11 gaps, 39 not applicable.

| Id | Status | Evidence |
| --- | --- | --- |
| CON-1 | met | This table. The gaps below are open. |
| CON-2 | met | This table. |
| CON-3 | met | This table: a deviation from a SHOULD is a gap with "SHOULD" in the text. |
| CON-4 | met | This file. |
| CFG-1 | met | `src/config/config.cpp`; one optional JSON file (`MV_CONFIG_FILE`). |
| CFG-2 | met | `tests/unit/test_config.cpp` "config precedence and validation". |
| CFG-3 | met | Unknown environment variables are ignored (README, Settings). |
| CFG-4 | met | Exit 78 with the name of the setting. Tested with the image. |
| CFG-5 | met | README "Settings" (name, default, restart), SPECIFICATION §9 (meaning). |
| CFG-6 | met | `MXL_HISTORY_DURATION_NS` and `STATE_DIR` are read next to the older `MV_` names (`tests/unit/test_config.cpp`). |
| CFG-7 | met | There are no secrets; the export says `"secrets": false`. |
| CFG-8 | met | Nothing is fetched at start. Pictures from URLs use the proxy and `no_proxy` (README). |
| CFG-9 | met | The environment wins over `settings.json`, and an import leaves the identity out; `routes.json` and `layouts.json` hold no identity, address or port. |
| MXL-1 | met | `src/domain/scan.cpp`: one scan per second for all readers, and at once for a domain that is not in it; two domains with one id: the one with the flow, then the original (the reader fix of this release, `tests/unit/test_config.cpp`). |
| MXL-2 | met | `Engine` creates the domain; `tests/integration/mosaic.sh`. |
| MXL-3 | met | Without a configured id: log `domain_id_mismatch`, the file stays (SPECIFICATION §5.2). With one: MXL-4. |
| MXL-4 | met | Only `MV_OUTPUT_DOMAIN_DIR` is written; a mirror, or a directory with another id than the configured one, exits 78 (`tests/integration/own_domain.py`). Without a configured id a directory with another id is written, but never cleaned up or removed. |
| MXL-5 | met | `domain_def.json` and `options.json` are only written when they are missing (§5.2). Same files after a restart, tested. |
| MXL-6 | met | No `hostIPC` in `deploy/`; tested in a container with its own IPC namespace. |
| MXL-7 | met | Reads `video/v210`, `video/v210a`, `audio/float32`; writes `video/v210`, `audio/float32`. |
| MXL-8 | met | The flow id depends on the format; README says which settings change it. `tests/integration/nmos_state.py`. |
| MXL-9 | met | `MV_HISTORY_DURATION_NS`, default 200 ms. |
| MXL-10 | met | README "What an instance writes and needs". |
| MXL-11 | met | The hint of the audio flow is the largest commit: the samples of one frame of the head, rounded up (960 at 50p, 801 at 59.94). Video is 1. `tests/integration/audio_commit.py`. |
| MXL-12 | met | `tests/integration/reopen.py`: 21 cases, the new picture and the new sound within 3 s; 9 of them also with `MV_HOLD_MS=5000`. Also a mirror and its origin with the same domain id, one of them dead, and copied files of a dead flow. |
| MXL-13 | met | Video: `input_missing_grains_total`, `input_late_grains_total`, `input_resyncs_total`. Audio: `input_missing_samples_total` (`tests/integration/reopen.py` "pause"). |
| MXL-14 | met | `MV_INPUT_OFFSET_GRAINS`. |
| MXL-15 | met | Commit in `docker/Dockerfile` and `.github/workflows/ci.yaml`. |
| MXL-16 | not applicable | A rule for the whole installation; the commit is in the label `io.dmf.mxl.revision` and in `mxl_multiviewer_info`. |
| MXL-17 | met | No change of the commit so far; it would be an entry of its own in `CHANGELOG.md`. |
| MXL-18 | met | Clean-up and removal only with the own id in `domain_def.json`, read again right before; never with another domain inside. `tests/integration/own_domain.py`. |
| TIM-1 | met | `mxlGetCurrentIndex()` and the index functions of MXL (§5.4). |
| TIM-2 | met | The heads are paced by TAI (§5.4). |
| TIM-3 | met | Log `timing_untrusted`, `timing_trusted` in `/readyz` and as metric; the start goes on. |
| TIM-4 | met | Video and audio of a head are written by one thread for the same TAI time. |
| TIM-5 | gap | Documented (README, SPECIFICATION §5.4). SHOULD: there is no metric for the delay. |
| NMOS-1 | met | nmos-cpp; `tests/nmos/amwa.sh` runs the AMWA suites (by hand). |
| NMOS-2 | met | `src/nmos/node.cpp`. |
| NMOS-3 | met | UUIDv5, §4.1; the same ids after a restart in `tests/integration/nmos_state.py`. |
| NMOS-4 | met | The id depends on the fixed input or head number (§4.1). |
| NMOS-5 | met | `tests/unit/test_config.cpp` "uuid v5 ids". |
| NMOS-6 | met | `NMOS_LABEL`. |
| NMOS-7 | met | On node and device, `tests/integration/nmos_state.py`. |
| NMOS-8 | met | `MV In <n>:Video`, `MV Out <h>:Video` and so on (§4.1). |
| NMOS-9 | met | README "What an instance writes and needs", §4.1. |
| NMOS-10 | met | Labels are unique within the node. |
| NMOS-11 | not applicable | Labels cannot be changed by a user. |
| NMOS-12 | met | `MV_MAX_INPUTS`, `MV_OUTPUTS`, `MV_OUTPUT_FORMAT`, `MV_AUDIO_CHANNELS`. |
| NMOS-13 | met | §4.1. |
| NMOS-14 | met | Default `false`; no browse, no mDNS, no Avahi or D-Bus (§4.1). |
| NMOS-15 | met | Registry killed and back empty: the node returns, `tests/integration/nmos_state.py`. |
| NMOS-16 | met | `src/config/config.cpp`, `src/nmos/node.cpp`. |
| NMOS-17 | met | A loopback address in `NMOS_HOST_ADDRESS` exits 78; the default is the first non-loopback IPv4. |
| NMOS-18 | met | `PREVIEW_WHEP_URL`, `PREVIEW_HLS_URL`. |
| NMOS-19 | met | Also after a format change, `tests/integration/nmos_state.py`. |
| NMOS-20 | met | `tests/integration/mosaic.sh`, `reopen.py`. |
| NMOS-21 | met | `tests/integration/reopen.py` "off_on". |
| NMOS-22 | met | `tests/integration/nmos_state.py`. The exception is NMOS-26. |
| NMOS-23 | met | State `waiting`, then `running` when the flow appears; `tests/integration/mosaic.sh`. |
| NMOS-24 | met | `routes.json`; tested with a killed and restarted container. |
| NMOS-25 | met | It only reads other nodes (labels from the Query API). |
| NMOS-26 | met | `master_enable` false on a sender stops the writing and removes the flow (`tests/integration/sender_enable.py`). |
| NMOS-27 | met | The API answers as soon as the process listens; nothing at start holds it up. |
| NET-1 | met | README "Ports", also the ports of MediaMTX; the NMOS WebSocket port is `NMOS_PORT` + 1. |
| NET-2 | met | All ports are settings. Not covered by an automated test. |
| NET-3 | met | Exit 75, tested with the image. |
| NET-4 | met | `deploy/mxl-multiviewer.yaml` uses the pod network. |
| NET-5 | gap | `TSL_ENABLE` is `true` by default. The input only sets lamps, borders and names on the wall. |
| NET-6 | met | MediaMTX takes RTSP on `127.0.0.1` only (`src/ops/mediamtx.cpp`). |
| NET-7 | gap | Works behind an HTTPS proxy under its own name, with `PREVIEW_WHEP_URL` / `PREVIEW_HLS_URL` set for the WebRTC preview (without them the page uses the ports of the built-in MediaMTX). SHOULD: the UI uses absolute paths and does not work under a sub-path. |
| NET-8 | gap | SHOULD: a picture (at most 8 MiB) is sent in one request. |
| HLT-1 | met | Only the media threads of the process count (10 s without a pass; `tests/unit/test_config.cpp` "livez"). |
| HLT-2 | met | `tests/integration/nmos_state.py`, `tests/unit/test_config.cpp` "readyz". "Registered" means that the Query API has returned the node; after an unclean end this can still be the record of the old process, and `/readyz` is then 200 a moment early. |
| HLT-3 | met | Inputs are not part of it. |
| HLT-4 | gap | The NMOS port (nmos-cpp) has no limit for connections and shares the open files with the web port: many idle connections there can keep the probes from answering. The web port is right: `tests/integration/slow_client.sh`: 100 ms with a stalled client. At most 256 web connections, 1200 idle ones tested (`tests/unit/test_http.cpp` with 600). Not measured under full GPU load. |
| HLT-5 | not applicable | The start takes less than a second. |
| HLT-6 | met | README "Exit codes"; 75, 78 and 143 tested with the image. |
| SHD-1 | met | 143 after 2 to 5 s in the lab, node deleted, then the domain removed. `tests/integration/mosaic.sh`. |
| SHD-2 | met | A mirror and the MXL root itself are never removed (§5.2). |
| SHD-3 | met | MediaMTX gets SIGTERM, then SIGKILL after 3 s (§8.4). |
| SHD-4 | met | 5.1 s with a dead registry, tested with the image. |
| SHD-5 | met | SIGKILL and start with the domain left behind, tested with the image. |
| SHD-6 | met | Stop and start in any order; `tests/integration/nmos_state.py`. When two instances overlap, the one that ends leaves the domain of the other alone (`tests/integration/domain_overlap.py`). |
| STA-1 | met | `MV_STATE_DIR`, default `/config`. |
| STA-2 | gap | Uploaded pictures are in `<MV_STATE_DIR>/images/`, next to the operator state, not in a directory of their own setting. |
| STA-3 | met | README "What an instance writes and needs". |
| STA-4 | met | Settings, layouts and routes are read before the first frame. |
| STA-5 | met | `writeFileAtomic()` in `src/util/atomicfile.cpp`. No database. |
| STA-6 | met | No paths, addresses or ports, except settings saved in the UI, over which the environment wins. |
| STA-7 | met | Older layouts are migrated and a `.bak` is kept; an unreadable file is moved aside, not deleted. There is no clear message for a file of a newer version. |
| STA-8 | not applicable | There is no library. |
| STA-9 | met | A missing picture shows `NO IMAGE` with the reason; an import lists it in `missing_images`. |
| STA-10 | not applicable | There is no library volume. An uploaded picture is renamed into place when it is complete. |
| STA-11 | met | The old state stays, `state_write_failed` is logged, media goes on; tested with a full volume. The API still answers 200 to a layout change that was not saved. |
| STA-12 | not applicable | There is no playback. |
| STA-13 | not applicable | There are no secrets. |
| EXP-1 | met | `GET /api/v1/config/export`: settings, layouts, routes. |
| EXP-2 | met | `POST /api/v1/config/import`; routes apply at the next start. |
| EXP-3 | met | README; missing pictures in `missing_images`. |
| EXP-4 | not applicable | There are no secrets. |
| EXP-5 | met | Pictures are referenced by file name or URL. |
| API-1 | met | README "API". SHOULD: there is no OpenAPI document. |
| API-2 | met | `/api/v1/events`; `tests/integration/slow_client.sh`. |
| API-3 | met | The state comes from the server over the WebSocket. |
| API-4 | not applicable | There is no token. |
| API-5 | met | `/api/v1/info`, `mxl_multiviewer_info`. |
| OBS-1 | met | `src/ops/metrics.cpp`. |
| OBS-2 | met | `mxl_multiviewer_`. |
| OBS-3 | met | SPECIFICATION §10. New names are only added. |
| OBS-4 | met | Input, head, state and reason numbers or fixed words. |
| OBS-5 | met | `mxl_multiviewer_info{version,mxl_revision,backend}`. |
| OBS-6 | met | `mxl_multiviewer_timing_trusted`. |
| OBS-7 | not applicable | No real-time scheduling. |
| OBS-8 | met | Late and missed frames per head; late, missing and unsupported grains and missing audio samples per input. |
| OBS-9 | met | `/metrics` is made from counters in memory, on the web thread. |
| OBS-10 | met | JSON lines with a level on stdout. SHOULD: there is no general rate limit for repeated errors. |
| OBS-11 | met | `tests/unit/test_config.cpp` "metrics". |
| PRV-1 | met | Shared mode, `tests/integration/preview.sh`. |
| PRV-2 | met | Own mode, `tests/integration/preview.sh`. |
| PRV-3 | met | RTSP over TCP (§8.4). |
| PRV-4 | met | `<PREVIEW_PATH_PREFIX>/heads`. |
| PRV-5 | met | The UI uses the two settings; only the built-in server is addressed by the host name of the page. |
| PRV-6 | met | One H.264 stream for all heads. There is no audio in the preview. |
| PRV-7 | gap | SHOULD: the stream is published all the time, not only while somebody watches. |
| PRV-8 | met | The preview is not part of readiness; `/statusz` and the UI show the error. |
| WID-1 | met | `tests/unit/test_preview.cpp`. |
| WID-2 | met | `/widget/head`, `/widget/tile-editor`. |
| WID-3 | met | Default `'self'`; an invalid value exits 78 (tested with the image). |
| WID-4 | met | `tests/unit/test_preview.cpp`. |
| WID-5 | met | 400, 404, and 405 with `Allow: GET` on `/widgets`. |
| WID-6 | met | `web/src/components/WidgetPage.vue`. |
| WID-7 | met | 480×270 and 600×400. Not checked by a test. |
| WID-8 | gap | The tile editor is made for a mouse; the size of its targets was not measured. |
| WID-9 | gap | It reconnects by itself and shows `API unreachable` when the API is gone. While only the WebSocket is lost it polls every 2 s without a sign in the widget (the full UI shows one). |
| WID-10 | met | The tile editor saves a layout only with Save. |
| WID-11 | met | There is no login. |
| WID-12 | met | `theme` is optional. `head` is required since 1.4.0. |
| TAL-1 | met | TSL 5.0 over UDP, and over TCP with the DLE/STX wrapper. |
| TAL-2 | not applicable | For a vision mixer. |
| TAL-3 | not applicable | For a vision mixer. |
| TAL-4 | not applicable | For a vision mixer. |
| TAL-5 | not applicable | For a vision mixer. |
| TAL-6 | met | `TSL_UDP_PORT`; README "Tally (TSL)": index i is input i + 1, or `TSL_MAP`. |
| TAL-7 | not applicable | No signal is passed through. |
| SEC-1 | met | uid 1000 in the image; tested with uid 12345. |
| SEC-2 | met | Tested with all capabilities dropped and `no-new-privileges`, on CPU and GPU. |
| SEC-3 | met | Tested with a read-only root file system; `/tmp` 16 MiB. |
| SEC-4 | not applicable | It writes its output domain into the MXL root. |
| SEC-5 | gap | Pictures: at most 8 MiB, the name cannot leave the directory. The request (at most 16 MiB) is held in memory. |
| RES-1 | met | `docs/performance.md`: CPU on a Xeon Gold 6136. Memory: README. |
| RES-2 | met | No fixed CPUs; the number of threads follows the affinity mask of the process. |
| RES-3 | not applicable | There are no memory checks. |
| RES-4 | met | No CPU flags beyond the x86-64 baseline; Blend2D detects features at run time. |
| RES-5 | met | Ordinary threads; nothing prevents exclusive CPUs. |
| RES-6 | met | README "What an instance writes and needs". |
| RT-1 | not applicable | No real-time scheduling. |
| RT-2 | not applicable | No real-time scheduling. |
| RT-3 | not applicable | No real-time scheduling. |
| RT-4 | not applicable | No real-time scheduling. |
| RT-5 | not applicable | No real-time scheduling. |
| GPU-1 | met | Optional (README); 667 MiB with 16 inputs to 2160p50 (`docs/performance.md`). |
| GPU-2 | met | `MV_BACKEND=auto`; `mxl_multiviewer_info{backend}` shows the active one. |
| GPU-3 | met | A CUDA error composes on the CPU (`cuda_compose_fallback`), no NVENC encodes with x264. A full GPU was not tested. |
| CLS-1 | not applicable | Not a gateway. |
| CLS-2 | not applicable | Not a permanent function. |
| CLS-3 | not applicable | Not a gateway. |
| CLS-4 | not applicable | Not a gateway. |
| CLS-5 | not applicable | Not a gateway. |
| CLS-6 | not applicable | Not a replication agent. |
| REL-1 | met | Tags `X.Y.Z` are never pushed twice (`.github/workflows/container.yaml`). |
| REL-2 | met | `CHANGELOG.md`. |
| REL-3 | met | `.github/workflows/container.yaml`; `.version` from the next image on. |
| REL-4 | met | A version tag builds the image only after `ci.yaml` (unit and integration tests) passed on that commit. This job has not run on GitHub yet. |
| REL-5 | met | `tests/integration/mosaic.sh`, `tests/integration/nmos_state.py`. |
| REL-6 | met | README, `CHANGELOG.md`, `LICENSE`, `THIRD_PARTY_LICENSES.md` with the texts in the image, `deploy/`. |
| REL-7 | met | Examples use documentation addresses. The history of the repository is not rewritten. |
| REL-8 | gap | The release has tag, image digest and notes. Commit, MXL commit, rollback and hardware tests are not listed for every release. |
| REL-9 | met | In `CHANGELOG.md`. |
| PLT-1 | not applicable | For the platform. |
| PLT-2 | not applicable | For the platform. |
| PLT-3 | not applicable | For the platform. |
| PLT-4 | not applicable | For the platform. |
| PLT-5 | not applicable | For the platform. |
| PLT-6 | not applicable | For the platform. |
| PLT-7 | not applicable | For the platform. |
| PLT-8 | not applicable | For the platform. |
| PLT-9 | not applicable | For the platform. |
| PLT-10 | not applicable | For the platform. |
| PLT-11 | not applicable | For the platform. |
