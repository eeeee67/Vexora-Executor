# Security policy

Report vulnerabilities privately to the repository maintainer. Include the build, affected component, impact, and enough information to validate and repair the issue. Keep credentials, personal logs, and unknown binaries out of reports.

Vexora runs Luau through its own Windows host with a current-user pipe, peer process validation, and execution and output limits. The native process runs with the desktop user's permissions. Use authorized Roblox Studio workflows for experience testing. The project's scope is the standalone workspace, its own test host, and supported Studio tools.
