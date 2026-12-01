// Copyright (C) 2026 Alexandre and contributors. GPL-3.0-or-later; see LICENSE.
using System.Windows.Threading;
using Mkwmp.App.Controls;
using Mkwmp.Core;

namespace Mkwmp.App.ViewModels;

/// <summary>
/// The launcher is retired (1.6.5, <see cref="Retirement"/>): its interface is part of mkw-recomp since 0.1.21, and
/// MKWMP is played as a mod of mkw-recomp itself. The window opens on a card that cannot be closed and says so: the
/// guide, mkw-recomp's download, the mod's download, the player's gamertag and PIN (the mod signs in with them) with the
/// game folder the launcher set up, and Quit. PLAY never starts a game. Another card (a required update of the launcher,
/// which is still installed by itself) may take its place for a while; once that one closes, this one is back.
/// </summary>
public sealed partial class ShellViewModel
{
    private RetiredModal? _retiredModal;

    /// <summary>
    /// True in a real run (<see cref="LauncherOptions.Retired"/>, set by App); the screenshot harness and the in-game
    /// overlay host leave it off (the harness shows the card with <c>--modal retired</c>).
    /// </summary>
    public bool Retired { get; set; }

    /// <summary>Shows the card when nothing else is open over the page (the window's start, PLAY, any card closing).</summary>
    public void ShowRetiredNotice()
    {
        if (!Retired || IsOverlay || _modal is RetiredModal)
        {
            return;
        }
        if (_modal is not null)
        {
            return; // that card first (a required update): when it closes, this one comes back
        }
        ShowModal(_retiredModal ??= new RetiredModal(this));
    }

    /// <summary>
    /// The window opens: the card, and no start with the system any more (a retired launcher has nothing to do at
    /// login, and its tray is no way to the game).
    /// </summary>
    public void StartRetired()
    {
        if (!Retired)
        {
            return;
        }
        if (Launcher.Settings.Background.StartWithSystem)
        {
            _ = UpdateSettingsAsync(s => s with { Background = s.Background with { StartWithSystem = false } });
        }
        ShowRetiredNotice();
    }

    /// <summary>A card closed: the retired card comes back once the change settled (not inside the setter that closed it).</summary>
    private void RetiredAfterModalClosed()
    {
        if (Retired)
        {
            _dispatcher.BeginInvoke(DispatcherPriority.Background, ShowRetiredNotice);
        }
    }
}

/// <summary>The retired launcher's card (<see cref="ShellViewModel.ShowRetiredNotice"/>).</summary>
public sealed class RetiredModal : ModalViewModel
{
    private readonly ShellViewModel _shell;

    public RetiredModal(ShellViewModel shell)
    {
        _shell = shell;
        var s = shell.S;
        Title = s["retired.title"];
        Body = s["retired.body"];
        CanDismiss = false;
        // At most four buttons and Quit: the card is as tall as the screen allows. The links' addresses show in a toast
        // where the browser may not come to the front (Proton, Game Mode: Links.Open).
        Actions.Add(new ModalAction(s["retired.guide"], () => Links.Open(shell, Retirement.Guide), ButtonKind.Primary, isDefault: true));
        Actions.Add(new ModalAction(s["retired.recomp"], () => Links.Open(shell, Retirement.RecompReleases)));
        Actions.Add(new ModalAction(s["retired.mod"], () => Links.Open(shell, Retirement.ModReleases)));
        var settings = shell.Settings;
        var folder = shell.Launcher.Game.Install?.Root is { Length: > 0 } root ? root : null;
        if (settings.Name.Trim().Length > 0 && settings.Pin.Length > 0)
        {
            Actions.Add(new ModalAction(s["retired.pin"], () => ShowProfile(folder)));
        }
        else if (folder is not null)
        {
            Actions.Add(new ModalAction(s["retired.folder"], () => OpenFolder(folder)));
        }
        Bottom = new ModalAction(s["retired.quit"], shell.Quit);
    }

    private void OpenFolder(string folder)
    {
        if (!Links.ShowInFolder(folder))
        {
            _shell.ShowToast(_shell.S["retired.folder"], folder);
        }
    }

    /// <summary>
    /// The gamertag, its PIN and the server, to write down (the mod asks for them: "I already have a PIN"), and the
    /// game folder the launcher set up (docs/MKW-RECOMP.md: mkw-recomp can be updated in place there). A card over this
    /// one: closing it brings this one back (<see cref="ShellViewModel"/>.RetiredAfterModalClosed).
    /// </summary>
    private void ShowProfile(string? folder)
    {
        var s = _shell.S;
        var settings = _shell.Settings;
        var body = s.Format("retired.pin_body", ("name", settings.Name.Trim()), ("pin", settings.Pin), ("server", settings.Server));
        if (folder is not null)
        {
            body += "\n\n" + s.Format("retired.folder_line", ("folder", folder));
        }
        var card = new ModalViewModel { Title = s["retired.pin_title"], Body = body, CanDismiss = true };
        if (folder is not null)
        {
            card.Actions.Add(new ModalAction(s["retired.folder"], () => OpenFolder(folder), ButtonKind.Primary, isDefault: true));
        }
        card.Bottom = new ModalAction(s["common.close"], () => _shell.CloseModal(card));
        _shell.ShowModal(card);
    }
}
