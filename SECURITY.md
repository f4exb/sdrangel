# SDRangel Security Policy

## Reporting a Vulnerability

Please report suspected vulnerabilities in SDRangel privately through GitHub’s [Report a vulnerability form](https://github.com/f4exb/sdrangel/security/advisories/new).

If the form is unavailable, open a [GitHub issue](https://github.com/f4exb/sdrangel/issues/new) titled **Request for private security contact** and ask a maintainer how to reach them privately. Keep the issue limited to that request. Share technical details, recordings, logs, and proposed fixes only after a private channel is available. The SDRangel discussion group is public.

## What to Include

- **Version and component.** Give the release tag or commit, operating system, and how you installed SDRangel. Identify the affected component, such as the GUI, headless server, Web API, device plugin, or channel plugin.
- **Configuration and access.** Describe the conditions that matter. For a network issue, say where the service was listening, who could reach it, and whether a proxy was involved. For a radio or file-processing issue, name the input type and any hardware or plugin required.
- **Behavior and impact.** Explain what you expected, what happened, who could trigger it, and what they could affect. If the finding comes from code review, link to the relevant source and distinguish the behavior you verified from the outcome you inferred.
- **Evidence.** Include the smallest example that illustrates the issue. A synthetic I/Q sample, redacted log excerpt, crash trace, or source reference can be sufficient. Remove credentials, private communications, and identifying information.

A report is welcome even if you have only tested one version or do not have the affected radio hardware. If live transmission would be needed to verify a finding, send the available evidence or use an offline recording or simulated input. Please keep testing to systems and devices you own or have permission to use.

## Scope

This policy covers code and build or packaging files maintained in this repository, including SDRangel’s receive and transmit paths, bundled plugins, and network interfaces. If a report involves a hardware driver, external library, or separately maintained companion project, identify that dependency and describe how the issue affects SDRangel. It is fine if the responsible component is still uncertain.

## Coordinated Disclosure

Please keep follow-up in the private report while maintainers assess the affected versions, impact, and possible fixes. Coordinate publication of technical details with a maintainer so users can receive a fix or practical mitigation alongside the advisory. If you would like credit, include the name or handle to use, or indicate that you prefer to remain anonymous.
