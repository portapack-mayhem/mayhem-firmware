# Security Policy

## Reporting an Issue

If you find a security or stability issue in PortaPack Mayhem, you can submit a full, detailed report directly to the [GitHub issue tracker](https://github.com/portapack-mayhem/mayhem-firmware/issues/new/choose) with steps to reproduce.

If you have found a real, in-scope attack vector that must be disclosed privately, you can contact the developers via direct message (DM) on our [Discord server](https://discord.gg/tuwVMv3).

Please note that maintainers do not assist with obtaining CVE IDs or managing formal security advisories.

## Threat Model & Hardware Constraints

PortaPack Mayhem is a standalone embedded radio (SDR) firmware running on severely resource-constrained hardware:

- **Radio (RF) is not a practical exploit vector:** Sending an exact, crafted payload over the air to reliably exploit the firmware is practically impossible.
- **USB is not a security boundary:** Anyone with USB access can already flash arbitrary firmware to the device, so USB payloads are not a realistic attack vector.
- **Minimal firmware footprint:** Flash and RAM are tightly constrained. The firmware must remain minimal and cannot implement exhaustive security checks everywhere.

## In Scope

We care about practical bugs that impact stability or memory safety during normal operation:

- Applications freezing, hanging, or crashing during normal use
- RAM corruption and memory overwrites (e.g., out-of-bounds array access, buffer overflows, stack overflows, or unchecked writes)
- Memory leaks or heap issues that destabilize the device

## Out of Scope

- **RF or USB exploitation claims:** Reports relying on crafted over-the-air payloads or malicious USB input.
- **Missing defensive checks** that increase flash or RAM usage without fixing a real crash or corruption bug.
- **Vulnerabilities found *using* this tool:** Do not submit vulnerabilities discovered in other systems or targets using Mayhem.
- **Other repositories:** Report issues in related projects (such as MayhemHub) to their respective repositories.

## Attribution & Legal Disclaimer

If you use PortaPack Mayhem to discover vulnerabilities in external systems, we appreciate crediting the project in your research.

For legal usage guidelines and our full liability disclaimer, see [Intended Use and Legality](https://github.com/portapack-mayhem/mayhem-firmware/wiki/).
