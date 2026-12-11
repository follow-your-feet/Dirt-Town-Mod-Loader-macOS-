// Draws the shovel's belt icons in the game's style: white, thick round strokes, the blade an outline when
// empty and filled with a heap of soil when full. swift assets/make_icons.swift <out dir>
import AppKit

let size: CGFloat = 256
let stroke: CGFloat = 34   // in the upright glyph's units (360 long); about a tenth of the drawn icon

func icon(full: Bool) -> NSBitmapImageRep {
    let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(size), pixelsHigh: Int(size), bitsPerSample: 8,
                               samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB,
                               bytesPerRow: 0, bitsPerPixel: 0)!
    NSGraphicsContext.saveGraphicsState()
    NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: rep)
    let t = NSAffineTransform()
    // upright glyph, y down, handle at the top: turned so the handle points up right, fitted into the square
    t.translateX(by: size / 2, yBy: size / 2)
    t.rotate(byDegrees: -45)
    t.scaleX(by: 0.64, yBy: -0.64)
    t.translateX(by: 0, yBy: -185)
    t.concat()
    NSColor.white.set()
    func line(_ p: NSBezierPath) {
        p.lineWidth = stroke
        p.lineCapStyle = .round
        p.lineJoinStyle = .round
        p.stroke()
    }
    // the grip
    line(NSBezierPath(roundedRect: NSRect(x: -40, y: 8, width: 80, height: 44), xRadius: 14, yRadius: 14))
    // the shaft
    let shaft = NSBezierPath()
    shaft.move(to: NSPoint(x: 0, y: 52))
    shaft.line(to: NSPoint(x: 0, y: 205))
    line(shaft)
    // the blade
    let blade = NSBezierPath()
    blade.move(to: NSPoint(x: -58, y: 215))
    blade.line(to: NSPoint(x: 58, y: 215))
    blade.curve(to: NSPoint(x: 0, y: 352), controlPoint1: NSPoint(x: 62, y: 290), controlPoint2: NSPoint(x: 40, y: 330))
    blade.curve(to: NSPoint(x: -58, y: 215), controlPoint1: NSPoint(x: -40, y: 330), controlPoint2: NSPoint(x: -62, y: 290))
    blade.close()
    line(blade)
    if full {   // the blade filled, and a heap of soil on it, set off by a gap
        blade.fill()
        let heap = NSBezierPath()   // a lumpy heap, wider than the blade
        heap.move(to: NSPoint(x: -74, y: 198))
        heap.curve(to: NSPoint(x: -28, y: 150), controlPoint1: NSPoint(x: -76, y: 164), controlPoint2: NSPoint(x: -54, y: 146))
        heap.curve(to: NSPoint(x: 22, y: 140), controlPoint1: NSPoint(x: -14, y: 124), controlPoint2: NSPoint(x: 6, y: 126))
        heap.curve(to: NSPoint(x: 74, y: 198), controlPoint1: NSPoint(x: 52, y: 146), controlPoint2: NSPoint(x: 78, y: 166))
        heap.close()
        heap.fill()
        line(heap)
        NSGraphicsContext.current?.compositingOperation = .clear
        let gap = NSBezierPath()
        gap.move(to: NSPoint(x: -100, y: 207))
        gap.line(to: NSPoint(x: 100, y: 207))
        gap.lineWidth = 18
        gap.stroke()
        NSGraphicsContext.current?.compositingOperation = .sourceOver
        for (x, y, r) in [(-96.0, 238.0, 13.0), (92.0, 252.0, 11.0)] {   // crumbs
            NSBezierPath(ovalIn: NSRect(x: x - r, y: y - r, width: 2 * r, height: 2 * r)).fill()
        }
    }
    NSGraphicsContext.restoreGraphicsState()
    return rep
}

let out = CommandLine.arguments[1]
for (name, full) in [("shovel_empty", false), ("shovel_full", true)] {
    try! icon(full: full).representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: "\(out)/\(name).png"))
}
