# Admission authority regression

Run `python -B tests/protocol/test_admission.py -v`. The simulated room computes tags independently from the H01 service against deterministic fixture credentials. Cases cover proof of possession, context separation, false identity, malformed records, one-shot success, expiry and pending-challenge revocation. The suite uses a virtual monotonic clock and real HMAC-SHA256.
