# VS Code and Cline

Open the repository root in VS Code. In its PowerShell terminal, dot-source scripts/Enter-DevelopmentEnvironment.ps1 to load the x64 developer environment and locate the user-local SDK. Use the commands in the README for builds and tests. Source navigation and Git status use VS Code's built-in Git or the Git CLI.

Open Cline in a scratch branch. Ask it to inspect status and relevant files, propose a localized diff, and run the specific reviewed build or test command. Use per-action approval for commands, writes, commits, and remote operations. Compare its reported test results to real terminal output before reviewing a commit or draft pull request.
