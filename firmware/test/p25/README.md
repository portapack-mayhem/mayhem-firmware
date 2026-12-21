# P25 host tests

Run `bash firmware/test/p25/run_host_tests.sh` from the Mayhem repository root.
Requires a C and C++ compiler. These standalone tests use generated protocol data
only and do not require RF hardware.

The new P25 Phase I / Phase II RX applications are receive-only. Choose a known
control channel, enter up to two TGIDs (both zero allows all), select C4FM or
LSM/CQPSK, and wait for CRCs before enabling Follow. Find ctrl probes offsets of
the entered frequency. No persistent settings or full site/channel scan exists.
Encrypted and unverified voice are muted. Phase II downlink support is
experimental and requires a Phase I control channel and standard two-slot grants.

OP25 protocol/codeword work is credited in the source; see
https://github.com/boatbod/op25. Modified mbelib is under the ISC license;
see firmware/baseband/p25_codec/COPYRIGHT.
