using System.Diagnostics;
using System.Globalization;
using System.Text;

namespace VexoraApp;

internal enum InjectionMethod
{
    Auto,
    RobloxVtable,
    ThreadHijack,
    NtCreateThreadEx,
    CreateRemoteThread,
}

internal sealed record InjectionTarget(int Pid, string Name, string? Path)
{
    public bool IsRoblox => Name.Contains("Roblox", StringComparison.OrdinalIgnoreCase);
    public bool IsRobloxPlayer => Name.Equals("RobloxPlayerBeta.exe", StringComparison.OrdinalIgnoreCase);
    public override string ToString() =>
        Path is null or "" ? $"{Name}  ·  PID {Pid}" : $"{Name}  ·  PID {Pid}  ·  {Path}";
}

internal sealed record InjectionOutcome(
    bool Success, int Pid, string Method, long Module, string Message, string Diagnostic);

internal static class ProcessInjector
{
    private static readonly object ReportLock = new();

    public static string LastReport { get; private set; } = "No process injection has been attempted.";
    public static string HelperPath => Path.Combine(AppContext.BaseDirectory, "Native", "VexoraInjector.exe");

    public static string? CheckDeployment() => File.Exists(HelperPath)
        ? null
        : $"Missing Vexora injection helper: {HelperPath}. Extract the complete Release ZIP beside VexoraApp.exe.";

    public static string MethodArgument(InjectionMethod method) => method switch
    {
        InjectionMethod.RobloxVtable => "roblox",
        InjectionMethod.ThreadHijack => "threadhijack",
        InjectionMethod.NtCreateThreadEx => "ntcreatethreadex",
        InjectionMethod.CreateRemoteThread => "createremotethread",
        _ => "auto",
    };

    public static string MethodDisplayName(string method) => method switch
    {
        "roblox" => "Roblox threadless vtable (CFG + Heartbeat)",
        "threadhijack" => "thread hijack (no new thread)",
        "ntcreatethreadex" => "NtCreateThreadEx",
        "createremotethread" => "CreateRemoteThread",
        _ => method,
    };

    public static IReadOnlyList<InjectionTarget> ListTargets()
    {
        var targets = new List<InjectionTarget>();
        foreach (var process in Process.GetProcesses())
        {
            try
            {
                string name = process.ProcessName + ".exe";
                string? path = null;
                try { path = process.MainModule?.FileName; }
                catch (Exception error) when (error is System.ComponentModel.Win32Exception or InvalidOperationException or NotSupportedException) { }
                if (!string.IsNullOrWhiteSpace(name))
                    targets.Add(new InjectionTarget(process.Id, name, path));
            }
            finally
            {
                process.Dispose();
            }
        }
        return targets
            .OrderByDescending(target => target.IsRobloxPlayer)
            .ThenByDescending(target => target.IsRoblox)
            .ThenBy(target => target.Name, StringComparer.OrdinalIgnoreCase)
            .ThenBy(target => target.Pid)
            .ToArray();
    }

    public static async Task<InjectionOutcome> InjectAsync(int pid, string dllPath, InjectionMethod method,
        CancellationToken token = default, int timeoutMs = 8000)
    {
        if (CheckDeployment() is { } missing)
            return RecordFailure(pid, dllPath, MethodArgument(method), "helper_missing", missing);
        if (pid <= 0)
            return RecordFailure(pid, dllPath, MethodArgument(method), "invalid_pid", "Select a target process first.");
        if (string.IsNullOrWhiteSpace(dllPath))
            return RecordFailure(pid, dllPath, MethodArgument(method), "missing_dll", "Choose a DLL to inject.");
        string fullPath;
        try { fullPath = Path.GetFullPath(dllPath); }
        catch (Exception error) when (error is ArgumentException or NotSupportedException or PathTooLongException)
        {
            return RecordFailure(pid, dllPath, MethodArgument(method), "invalid_dll", error.Message);
        }
        if (!File.Exists(fullPath))
            return RecordFailure(pid, fullPath, MethodArgument(method), "missing_dll", $"DLL file not found: {fullPath}");

        string argument = MethodArgument(method);
        var info = new ProcessStartInfo
        {
            FileName = HelperPath,
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };
        info.ArgumentList.Add("--pid");
        info.ArgumentList.Add(pid.ToString(CultureInfo.InvariantCulture));
        info.ArgumentList.Add("--dll");
        info.ArgumentList.Add(fullPath);
        info.ArgumentList.Add("--method");
        info.ArgumentList.Add(argument);
        info.ArgumentList.Add("--timeout-ms");
        info.ArgumentList.Add(Math.Clamp(timeoutMs, 500, 60000).ToString(CultureInfo.InvariantCulture));

        using var process = new Process { StartInfo = info };
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(token);
        deadline.CancelAfter(TimeSpan.FromMilliseconds(Math.Clamp(timeoutMs, 500, 60000) + 4000));
        try
        {
            if (!process.Start())
                return RecordFailure(pid, fullPath, argument, "start_failed", "VexoraInjector did not start.");
        }
        catch (Exception error) when (error is System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            return RecordFailure(pid, fullPath, argument, "start_failed", error.Message);
        }

        var stdoutTask = process.StandardOutput.ReadToEndAsync();
        var stderrTask = process.StandardError.ReadToEndAsync();
        try
        {
            await process.WaitForExitAsync(deadline.Token).ConfigureAwait(false);
        }
        catch (OperationCanceledException)
        {
            try { if (!process.HasExited) process.Kill(entireProcessTree: true); }
            catch (Exception error) when (error is System.ComponentModel.Win32Exception or InvalidOperationException) { }
            if (token.IsCancellationRequested)
                throw;
            return RecordFailure(pid, fullPath, argument, "helper_timeout",
                "VexoraInjector did not return before the watchdog deadline.");
        }

        string stdout = await stdoutTask.ConfigureAwait(false);
        string stderr = await stderrTask.ConfigureAwait(false);
        var outcome = Parse(pid, fullPath, argument, process.ExitCode, stdout, stderr);
        Record(outcome);
        return outcome;
    }

    private static InjectionOutcome Parse(int pid, string dllPath, string requestedMethod, int exitCode,
        string stdout, string stderr)
    {
        string? errorLine = null;
        foreach (string raw in stdout.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries))
        {
            string line = raw.Trim();
            if (line.StartsWith("VEXORA_INJECT_OK ", StringComparison.Ordinal))
            {
                var values = ParseTokens(line["VEXORA_INJECT_OK ".Length..]);
                values.TryGetValue("method", out string? method);
                values.TryGetValue("module", out string? moduleText);
                long module = 0;
                if (!string.IsNullOrEmpty(moduleText))
                {
                    string trimmed = moduleText.StartsWith("0x", StringComparison.OrdinalIgnoreCase)
                        ? moduleText[2..] : moduleText;
                    long.TryParse(trimmed, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out module);
                }
                string resolvedMethod = method ?? requestedMethod;
                string message = $"Injected {Path.GetFileName(dllPath)} into PID {pid} with " +
                    $"{MethodDisplayName(resolvedMethod)} (module 0x{module:X}).";
                return new InjectionOutcome(true, pid, resolvedMethod, module, message,
                    string.IsNullOrWhiteSpace(stderr) ? stdout.Trim() : stderr.Trim());
            }
            if (line.StartsWith("VEXORA_INJECT_ERROR ", StringComparison.Ordinal))
                errorLine = line;
        }

        if (errorLine != null)
        {
            string detail = errorLine["VEXORA_INJECT_ERROR ".Length..];
            int messageIndex = detail.IndexOf(" message=", StringComparison.Ordinal);
            string human = messageIndex >= 0 ? detail[(messageIndex + 9)..] : detail;
            var values = ParseTokens(detail);
            values.TryGetValue("method", out string? errorMethod);
            return new InjectionOutcome(false, pid, errorMethod ?? requestedMethod, 0,
                $"Injection failed for PID {pid}: {human}",
                string.IsNullOrWhiteSpace(stderr) ? detail : stderr.Trim());
        }

        string diagnostic = string.IsNullOrWhiteSpace(stderr) ? stdout.Trim() : stderr.Trim();
        if (diagnostic.Length == 0) diagnostic = $"VexoraInjector exited with code {exitCode}.";
        return new InjectionOutcome(false, pid, requestedMethod, 0,
            $"Injection failed for PID {pid} (exit code {exitCode}): {diagnostic}",
            diagnostic);
    }

    private static Dictionary<string, string> ParseTokens(string text)
    {
        var values = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (string token in text.Split(' ', StringSplitOptions.RemoveEmptyEntries))
        {
            int equals = token.IndexOf('=');
            if (equals <= 0) continue;
            values[token[..equals]] = token[(equals + 1)..];
        }
        return values;
    }

    private static InjectionOutcome RecordFailure(int pid, string dllPath, string method, string code, string detail)
    {
        var outcome = new InjectionOutcome(false, pid, method, 0, detail, $"code={code} {detail}");
        Record(outcome);
        return outcome;
    }

    private static void Record(InjectionOutcome outcome)
    {
        string summary = outcome.Success
            ? $"SUCCESS · PID {outcome.Pid} · {MethodDisplayName(outcome.Method)} · {outcome.Message}"
            : $"FAILED · PID {outcome.Pid} · {MethodDisplayName(outcome.Method)} · {outcome.Message}";
        lock (ReportLock)
            LastReport = $"[{DateTime.Now:yyyy-MM-dd HH:mm:ss}] {summary}";
    }
}
