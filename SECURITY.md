# Security Policy

## Supported Versions

Crescendo Engine is currently under active development as an SDK Preview. Security updates are prioritized for the latest revision of the engine.

| Version | Supported |
| --- | --- |
| Latest `main` branch | :white_check_mark: |
| Latest SDK Preview release, if available | :white_check_mark: |
| Previous SDK Preview releases | :x: |
| Unofficial forks and modified distributions | :x: |

Long-term support (LTS) versions may be introduced once Crescendo Engine reaches a stable release.

## Reporting a Vulnerability

Black Osprey Digital takes the security of Crescendo Engine and its users seriously.

If you discover a potential security vulnerability, please report it privately through the [GitHub Security Advisories](https://github.com/BlackOspreyDigital/CrescendoEngine/security/advisories) page using the **Report a vulnerability** option.

Please do not disclose security vulnerabilities through public GitHub issues, discussions, or pull requests before they have been reviewed.

### Reporting Guidelines

When submitting a vulnerability report, please include:

- A description of the vulnerability.
- The affected engine version or commit hash.
- Operating system and relevant hardware configuration.
- Steps to reproduce the vulnerability.
- Relevant logs, crash reports, or proof-of-concept files.
- Potential security impact.

Please remove sensitive personal information, credentials, and private project data from submitted materials.

### Scope

This security policy covers the publicly distributed components of Crescendo Engine, including:

- Crescendo Engine Core and runtime.
- Spectra Editor.
- Lemur runtime tooling.
- Crescendo Packer and asset processing tools.
- Asset importers and serialization systems.
- Virtual File System (VFS) and project loading.
- Engine-provided scripting and networking interfaces, where applicable.
- Official SDK distribution and build infrastructure.

Vulnerabilities originating in third-party dependencies should also be reported to their respective maintainers.

Private game projects, proprietary assets, and unofficial modifications are outside the scope of this policy.

### Response Process

Black Osprey Digital aims to:

- Acknowledge vulnerability reports within 7 days.
- Assess the validity, severity, and impact of reported vulnerabilities.
- Provide progress updates when meaningful developments occur.
- Develop and validate fixes for confirmed vulnerabilities.
- Coordinate public disclosure with the reporting party where appropriate.

Reports that cannot be reproduced, fall outside the scope of this policy, or do not constitute a security vulnerability may be closed with an explanation.

Response and remediation timelines may vary depending on severity, complexity, and available development resources.

## Responsible Disclosure

We ask security researchers to act in good faith, respect user privacy, and allow reasonable time for investigation and remediation before publicly disclosing vulnerabilities.

Black Osprey Digital appreciates responsible security research and contributions that improve the reliability and security of Crescendo Engine.
