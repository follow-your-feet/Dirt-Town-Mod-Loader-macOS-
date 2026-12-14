// Draws the autopilot's belt icon in the game's style: white, thick round strokes; a winding route from a start
// point to a flag. swift assets/make_icon.swift <out dir>
import AppKit

let size: CGFloat = 256
let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size), pixelsHigh: Int(size), bitsPerSample: 8,
                           samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB,
                           bytesPerRow: 0, bitsPerPixel: 0)!
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
NSColor.white.set()
let route = NSBezierPath()   // y up: from the start bottom left, an S, to the flag's foot
route.move(to: NSPoint(x: 52, y: 46))
route.curve(to: NSPoint(x: 112, y: 128), controlPoint1: NSPoint(x: 150, y: 40), controlPoint2: NSPoint(x: 160, y: 110))
route.curve(to: NSPoint(x: 172, y: 150), controlPoint1: NSPoint(x: 60, y: 146), controlPoint2: NSPoint(x: 100, y: 196))
route.lineWidth = 22
route.lineCapStyle = .round
route.lineJoinStyle = .round
route.setLineDash([30, 26], count: 2, phase: 0)
route.stroke()
NSBezierPath(ovalIn: NSRect(x: 52 - 24, y: 46 - 24, width: 48, height: 48)).fill()   // the start
let pole = NSBezierPath()
pole.move(to: NSPoint(x: 186, y: 140))
pole.line(to: NSPoint(x: 186, y: 236))
pole.lineWidth = 22
pole.lineCapStyle = .round
pole.stroke()
let flag = NSBezierPath()
flag.move(to: NSPoint(x: 186, y: 236))
flag.line(to: NSPoint(x: 244, y: 210))
flag.line(to: NSPoint(x: 186, y: 184))
flag.close()
flag.lineWidth = 12
flag.lineJoinStyle = .round
flag.fill()
flag.stroke()
NSGraphicsContext.restoreGraphicsState()
try! rep.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: "\(CommandLine.arguments[1])/autopilot.png"))
