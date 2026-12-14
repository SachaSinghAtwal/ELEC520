# Task B   Communications and membership

Read the adjacent master prompt for shared requirements. Work only on this assignment. Report any need to change a shared contract to the lead before editing it.

Own peer transport and security. Use encrypted ESP-NOW direct subscriptions and bridge reporting. All ESPs have Ra-02. Use LoRa for admission and limited authenticated fallback under approved lab settings. H01 alone admits new devices. Use unique USB-provisioned secrets, fresh proof of possession and secure peer-key provisioning. Never send reusable keys. Enforce permissions at each receiver. Persist human-clearable blocks after three attributable failures. Throttle unverified claims separately.

On H01 loss preserve approved peer operation, allow authenticated return of known members and prohibit new joins. On G01 loss prefer N03, then only eligible C6/S3 backups. Only G01 automatically reclaims control. Use 1 s heartbeats, suspect at three misses, offline at 5 s and target takeover within 10 s. Deduplicate commands across paths. Keep remote outputs inhibited until authorised.
