import AppKit
import ApplicationServices
import Foundation

setbuf(stdout, nil)
let pid = pid_t(CommandLine.arguments[1])!
let mode = CommandLine.arguments[2]
let origin = CommandLine.arguments[3]
let root = AXUIElementCreateApplication(pid)
func fail(_ message: String) -> NSError {
    NSError(domain: "WorkspaceAccountAcceptance", code: 1, userInfo: [NSLocalizedDescriptionKey: message])
}
func attr(_ item: AXUIElement, _ key: CFString) -> CFTypeRef? {
    var raw: CFTypeRef?
    return AXUIElementCopyAttributeValue(item, key, &raw) == .success ? raw : nil
}
func find(_ item: AXUIElement, _ name: String, _ role: String, _ depth: Int = 0) -> AXUIElement? {
    if depth > 24 { return nil }
    if attr(item, kAXRoleAttribute as CFString) as? String == role {
        let labels = [kAXTitleAttribute, kAXDescriptionAttribute, kAXPlaceholderValueAttribute]
            .compactMap { attr(item, $0 as CFString) as? String }
        let staticValue = role == kAXStaticTextRole as String ? attr(item, kAXValueAttribute as CFString) as? String : nil
        let titleElement = attr(item, kAXTitleUIElementAttribute as CFString)
        let linkedLabel: String? = titleElement.flatMap { value in
            guard CFGetTypeID(value) == AXUIElementGetTypeID() else { return nil }
            let label = value as! AXUIElement
            return (attr(label, kAXValueAttribute as CFString) ?? attr(label, kAXTitleAttribute as CFString)) as? String
        }
        if (labels.contains(name) || staticValue == name || linkedLabel == name), (attr(item, kAXEnabledAttribute as CFString) as? Bool) != false { return item }
    }
    for child in attr(item, kAXChildrenAttribute as CFString) as? [AXUIElement] ?? [] {
        if let match = find(child, name, role, depth + 1) { return match }
    }
    return nil
}
func control(_ name: String, _ role: String) throws -> AXUIElement {
    let deadline = Date().addingTimeInterval(15)
    repeat {
        if let item = find(root, name, role) { return item }
        RunLoop.current.run(until: Date().addingTimeInterval(0.1))
    } while Date() < deadline
    throw fail("The application did not expose an enabled \(name) control.")
}
func sendKey(_ key: CGKeyCode, modifiers: CGEventFlags = []) {
    for down in [true, false] {
        let event = CGEvent(keyboardEventSource: nil, virtualKey: key, keyDown: down)!
        event.flags = modifiers
        event.postToPid(pid)
    }
}
func fill(_ name: String, _ value: String) throws {
    let field = try control(name, kAXTextFieldRole as String)
    guard AXUIElementSetAttributeValue(field, kAXFocusedAttribute as CFString, kCFBooleanTrue) == .success else {
        throw fail("The \(name) field refused focus.")
    }
    if name == "Password" {
        // A secure text field can deliberately withhold its value. The server
        // accepts the sign-in only after the actual password arrives.
        for code: CGKeyCode in [35, 0, 8, 40, 0, 5, 14, 27, 2, 14, 46, 31] { // package-demo
            for down in [true, false] {
                CGEvent(keyboardEventSource: nil, virtualKey: code, keyDown: down)?.postToPid(pid)
            }
        }
        return
    }
    let board = NSPasteboard.general
    board.clearContents()
    board.setString(value, forType: .string)
    sendKey(0, modifiers: .maskCommand)
    sendKey(9, modifiers: .maskCommand)
    // Let Qt consume the paste before the next field changes the global pasteboard.
    let deadline = Date().addingTimeInterval(3)
    repeat {
        let content = attr(field, kAXValueAttribute as CFString) as? String ?? ""
        if content == value { return }
        RunLoop.current.run(until: Date().addingTimeInterval(0.1))
    } while Date() < deadline
    throw fail("The \(name) field did not receive its value.")
}
func press(_ name: String) throws {
    let button = try control(name, kAXButtonRole as String)
    let status = AXUIElementPerformAction(button, kAXPressAction as CFString)
    guard status == .success else {
        throw fail("The \(name) action failed (AXError \(status.rawValue)).")
    }
}
func joinHostedCall() throws {
    func pressCard() throws -> AXError {
        let card = try control("Join call", kAXButtonRole as String)
        return AXUIElementPerformAction(card, kAXPressAction as CFString)
    }
    var status = try pressCard()
    if status == .invalidUIElement {
        // Loading the channel can replace its message delegate between lookup
        // and press. Reacquire it once unless the meeting already opened.
        if find(root, "Close call", kAXButtonRole as String) != nil { return }
        status = try pressCard()
    }
    if status == .cannotComplete {
        // AX can time out while Qt opens the meeting. The parent verifies the
        // actual hosted page and both media reports before it accepts a join.
        print("Join call returned AXError \(status.rawValue); checking the hosted meeting.")
        exit(75)
    }
    guard status == .success else {
        throw fail("The Join call action failed (AXError \(status.rawValue)).")
    }
}
guard AXIsProcessTrusted(), CGPreflightPostEventAccess() else { throw fail("The native desktop input permissions are unavailable.") }
switch mode {
case "login":
    try fill("Server address", origin)
    // The hosted accessibility press can time out before organization
    // discovery starts. Submit the focused field with its Return shortcut.
    sendKey(36) // Return
    try fill("Email or login", "package-member")
    try fill("Password", "package-demo")
    try press("Next")
    try press("Login")
case "join-call":
    try press("General Chat: Cassi hosted channel")
    try joinHostedCall()
case "close-call":
    try press("Close call")
case "update":
    try press("Profile")
    try press("App version")
    try press("Check for updates")
    _ = try control("Updates are not available for this platform.", kAXStaticTextRole as String)
    try press("Close")
case "logout":
    try press("Profile")
    try press("Sign out")
    _ = try control("Server address", kAXTextFieldRole as String)
case "quit":
    _ = NSRunningApplication(processIdentifier: pid)?.activate(options: [.activateIgnoringOtherApps])
    sendKey(12, modifiers: .maskCommand) // Q
default: throw fail("Unknown account test mode.")
}
