using System;
using System.Runtime.InteropServices;
using Microsoft.UI.Xaml;

namespace Pluteus.WinUI;

public sealed partial class MainWindow : Window
{
    public MainWindow()
    {
        InitializeComponent();
        var status = pluteus_repo_create(out var repo);
        ulong count = 0;
        if (status == 0)
        {
            try
            {
                status = pluteus_repo_count(repo, out count);
            }
            finally
            {
                pluteus_repo_destroy(repo);
            }
        }
        CatalogStatus.Text = status == 0
            ? $"Catalog items: {count}"
            : $"Could not read the catalog (status {status}).";
    }

    [DllImport("pluteus_c.dll", CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    private static extern int pluteus_repo_create(out IntPtr repo);

    [DllImport("pluteus_c.dll", CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    private static extern int pluteus_repo_count(IntPtr repo, out ulong count);

    [DllImport("pluteus_c.dll", CallingConvention = CallingConvention.Cdecl, ExactSpelling = true)]
    private static extern void pluteus_repo_destroy(IntPtr repo);
}
