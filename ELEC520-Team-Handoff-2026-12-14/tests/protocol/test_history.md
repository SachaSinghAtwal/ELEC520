# Accelerated history regression

Run `python -B tests/protocol/test_history.py -v`. One case advances 3,670 virtual seconds, checks seven overflow gaps and retention of a discrete event, drops the first storage acknowledgement and closes the host connection before resumption. It compares exact stored sequence IDs and verifies a new boot has a fresh identity namespace. The second case verifies that a conflicting ID does not partially commit a batch.
