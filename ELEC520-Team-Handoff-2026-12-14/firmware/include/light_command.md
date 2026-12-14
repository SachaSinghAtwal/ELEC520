# WROOM command validation

The WROOM loop calls `applyLightCommand` only for an authorised G01 peer record. The validator checks the target, resource, SET action, lease, owner deadline, boot, current state version and binary values. It increments the light version for every accepted command. A replay of those same bytes fails the expected-version check, and the simulated window target is unaffected. The command path is covered by the existing room control host suite.
