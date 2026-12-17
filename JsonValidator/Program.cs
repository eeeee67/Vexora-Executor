using System;

namespace JsonValidator;

internal static class Program
{
    private static int Main(string[] args)
    {
        string? input = null;

        if (args.Length > 0 && !string.IsNullOrWhiteSpace(args[0]))
            input = args[0];
        else
            input = Console.ReadLine();

        bool valid = JsonValidator.IsValid(input, out string? error);

        if (valid)
        {
            Console.WriteLine("JSON is valid.");
            return 0;
        }

        Console.Error.WriteLine(error ?? "Malformed JSON.");
        return 1;
    }
}