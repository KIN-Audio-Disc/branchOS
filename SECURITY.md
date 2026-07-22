# Security policy

## Reporting a vulnerability

Do not open a public issue for a suspected security vulnerability. Use GitHub's
private vulnerability reporting feature for this repository, or contact the
repository owner privately through the GitHub account `two1zero3`.

Include the affected revision, reproduction conditions, possible impact, and
whether physical device access is required. Reports concerning flash bounds,
target identification, image verification, bootloader preservation, or debug
access are especially important.

## Scope

This template is development infrastructure, not a certified secure-boot or
production update solution. Its flash utility validates target identity, image
bounds, loader identity, and programmed storage, but it does not authenticate
firmware for deployment. Product firmware must define its own threat model,
secure-boot chain, key handling, rollback protection, debug policy, and update
mechanism.

Third-party vulnerabilities in Ambiq, Arm, SEGGER, Python, or NSX components
should also be reported to the responsible upstream vendor.
