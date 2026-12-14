# Virtual room scenarios

Run `python -B tests/protocol/test_virtual_rooms.py -v`. The fixture models four ESP identities and host availability. It injects host, bridge and primary path loss before testing local and direct peer behavior. Assumed values for review are a 30-second window override, 26 °C opening threshold, 24 °C closing threshold and a three-second maximum automation sample age.

Authentication, reconciliation and transport delivery are fixture inputs. The model has a single view of membership and coordinator state. It does not simulate partition consensus, proof of possession, cryptographic provisioning, permanent blocks, radio performance or physical actuation. Model results supply test expectations for firmware. The modeled sample ID set is sized by the test cases.
