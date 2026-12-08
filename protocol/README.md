# Fit3 controller protocol v1

This project defines a controller frame format; it is not a Samsung protocol. The codec in `watch/control.h` and `Protocol.kt` defines a six-byte request: `01 type logical_id value request_lo request_hi`. Types are 1 SET, 2 GET and 3 TRIGGER; the request ID is a nonzero little-endian 16-bit integer. SET uses value 0 or 1; GET and TRIGGER use 0. The eight-byte response is `01 (type|80) logical_id state request_lo request_hi status 00`. State is 0 OFF, 1 ON or 255 unknown. Status is 0 verified success, 1 invalid, 2 unavailable, 3 backend failure, 4 timeout/unknown or 5 accepted. A TRIGGER acceptance has unknown state and does not confirm physical state.

## Current home controls path

The band does not send these binary frames to the phone. `transport_post` in `watch/transport.h` replies to the companion notification with a fixed command label from `nt_label` in `watch/notice.h`; the companion maps the exact label to a command. The native controls app uses IDs 1–8; the transport also has labels for IDs 9–24. `Backend.execute` in `Backend.kt` sends TRIGGER commands directly to Tuya cloud: IDs 1–7 select guarded toggle scenes and ID 8 invokes all-off. SET and GET fail closed without a network request. Acceptance means the cloud accepted the operation, not that a device's physical state was verified. A timeout leaves the outcome unknown; check the device before deciding to trigger it again.

The companion publishes results as `/user/home_result.bin` via `BandResult.kt`. The 48-byte file contains a sequence byte and status byte per ID (1–24); the sequence advances from 1 through 255 and wraps. `watch/home_controls.c` remembers the previous sequence before sending and polls for a changed sequence. Delivery is best effort: an unreachable or busy band can time out.

The binary frame format provides no authentication. A system using it must authenticate and authorize its own transport; the current notification-reply path is separate from the binary codec.
