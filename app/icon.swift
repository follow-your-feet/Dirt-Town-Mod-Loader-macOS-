// Draws the app icon: the shovel on a Dirt Town yellow tile. swift app/icon.swift <shovel.png> <out.png>
import AppKit
let a = CommandLine.arguments
let s: CGFloat = 1024
let img = NSImage(size: NSSize(width: s, height: s))
img.lockFocus()
NSColor(red: 0.96, green: 0.76, blue: 0.19, alpha: 1).setFill()
NSBezierPath(roundedRect: NSRect(x: 100, y: 100, width: 824, height: 824), xRadius: 185, yRadius: 185).fill()
img.unlockFocus()
let shovel = NSImage(contentsOfFile: a[1])!
// the icon is white: make a dark copy (dark fill masked by it), then lay that on the tile
let dark = NSImage(size: NSSize(width: 560, height: 560))
dark.lockFocus()
NSColor(red: 0.13, green: 0.11, blue: 0.09, alpha: 1).setFill()
NSRect(x: 0, y: 0, width: 560, height: 560).fill()
shovel.draw(in: NSRect(x: 0, y: 0, width: 560, height: 560), from: .zero, operation: .destinationIn, fraction: 1)
dark.unlockFocus()
img.lockFocus()
dark.draw(in: NSRect(x: 232, y: 232, width: 560, height: 560), from: .zero, operation: .sourceOver, fraction: 1)
img.unlockFocus()
let rep = NSBitmapImageRep(data: img.tiffRepresentation!)!
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: a[2]))
