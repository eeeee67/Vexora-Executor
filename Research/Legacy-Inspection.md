# Legacy static inspection

The upstream repository was cloned into Research/Roblox-Injector at commit 49f41025073c3e29cd03be71426decec7f8cc3bf. Inspection used llvm-readobj, CLR metadata readers, Authenticode inspection and ILSpy command-line inspection of the WinForms class. Legacy binaries were never run. [Upstream repository](https://github.com/kodda74/Roblox-Injector)

| File | Format and role | SHA-256 |
|---|---|---|
| Lua Executor.exe | Managed PE32, IL-only, explicitly x86. The WinForms launcher imports mscoree.dll, references mscorlib, System, System.Windows.Forms, System.Drawing and WeAreDevs_API. | C47F09324102A16F35F4E96AA33E8948A04847141F18DE456F379029908E528D |
| WeAreDevs_API.dll | Managed PE32 with IL-only flags and no x86-required flag. Imports mscoree.dll and references mscorlib, System, System.Core and System.Windows.Forms. Its managed types include an API facade and an injection-related helper. | 7C96AF6F6B4875F37FA72A22A2B0FC335E92BE80B1047E21A2017E6454E81B60 |
| exploit-main.dll | Native x86 PE32 DLL. No named or ordinal exports were reported. Imports D3DCOMPILER_47, D3D11, KERNEL32, USER32, GDI32, SHELL32, IMM32, XINPUT1_4, WININET and DBGHELP. The imports indicate access to graphics, input, internet and debug facilities, with behavior unverified. | 1B3C2CA68E4C345097076C73E8911BA65EF4FC5B35CB0B3CBD469BAEAC5B87E8 |
| Lua Executor.pdb | Microsoft MSF 7.0 debugging-symbol container. Symbol identity and source recovery were outside this inspection. | 12E1E42E7BF8F5A1399990E545FF5072B945E669E1CD3F359899C4BE86766692 |
| Lua Executor.exe.config | XML selecting CLR v4 and .NET Framework 4.7.2. | 47E5A0F101AF4151D7F13D2D6BFA9B847D5B5E4A98D1F4674B7C015772746CDF |
| README.md | Documents the single-window workflow, acknowledges instability, and describes antivirus detections. The detection claim is unverified. | D12F13E426FA128310EC1B3CFDFC6D77750EFC382B81B59C689788B0523491B7 |

All three PE binaries showed Authenticode status NotSigned. The public checkout had no visible license grant. The observed managed editor is a single RichTextBox with Clear, Execute, Attach and Admin controls. Clear resets the text. There is no tabbed navigation or structured diagnostic console in the inspected form. WinForms delegates execution-related actions to the separate managed API assembly. The native DLL's internals, protected-client communication paths and actual use of imported functions are outside this report.

At inspection, Vexora already had separate editor, library, settings and console panels on modern WinForms. Docking order obscured parts of the interface. Its dormant pipe client returned a canned acknowledgment, the native host was a prototype, and the DLL only ran a delimiter check. The legacy project's editable script input and direct actions were the reusable interaction ideas. The new runtime uses independently authored code and upstream Luau.
