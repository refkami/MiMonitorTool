import AppKit
import SwiftUI

@main
struct GProControlApp: App {
    @StateObject private var state = AppState()

    init() {
        NSApplication.shared.setActivationPolicy(.accessory)
    }

    var body: some Scene {
        MenuBarExtra {
            PanelContent(state: state)
        } label: {
            if state.adbMissing {
                Image(systemName: "exclamationmark.circle")
            } else if !state.configured {
                Image(systemName: "questionmark.circle")
            } else {
                Image(systemName: state.online ? "display" : "display.trianglebadge.exclamationmark")
            }
        }
        .menuBarExtraStyle(.window)
    }
}

@MainActor
final class FloatingWindows {
    static let shared = FloatingWindows()
    private var settingsWindow: NSWindow?
    private var remotePanel: NSPanel?

    func showSettings(state: AppState) {
        state.settingsOpenNonce += 1
        if let win = settingsWindow {
            win.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            return
        }
        let host = NSHostingController(rootView: SettingsView(state: state) { [weak self] in
            self?.settingsWindow?.close()
        })
        let win = NSWindow(contentViewController: host)
        win.title = "GProControl 设置"
        win.styleMask = [.titled, .closable, .miniaturizable]
        win.setContentSize(NSSize(width: 500, height: 560))
        win.center()
        win.isReleasedWhenClosed = false
        settingsWindow = win
        win.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    func showRemote(state: AppState) {
        if let panel = remotePanel {
            panel.title = "\(state.monitorName) · 遥控器"
            panel.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            return
        }
        let host = NSHostingController(rootView: RemotePanelView(state: state))
        let panel = NSPanel(contentViewController: host)
        panel.title = "\(state.monitorName) · 遥控器"
        panel.styleMask = [.titled, .closable, .utilityWindow, .nonactivatingPanel]
        panel.isFloatingPanel = true
        panel.level = .floating
        panel.hidesOnDeactivate = false
        panel.setContentSize(NSSize(width: 248, height: 340))
        panel.center()
        panel.isReleasedWhenClosed = false
        remotePanel = panel
        panel.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }
}
