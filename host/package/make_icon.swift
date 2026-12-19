// Draws the app's icon: an original picture of a donut (pink icing and sprinkles) on a burst of light, the same one
// the launcher shows (ui_pages.h). Usage: swift make_icon.swift out.png   (writes a 1024x1024 PNG)
import AppKit

let size = 1024
guard CommandLine.arguments.count > 1 else {
    fputs("usage: make_icon.swift out.png\n", stderr)
    exit(2)
}
let outPath = CommandLine.arguments[1]

guard let rep = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: size, pixelsHigh: size, bitsPerSample: 8,
                                 samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB,
                                 bytesPerRow: 0, bitsPerPixel: 0),
      let ctx = NSGraphicsContext(bitmapImageRep: rep) else {
    fputs("could not create the drawing context\n", stderr)
    exit(1)
}
NSGraphicsContext.saveGraphicsState()
NSGraphicsContext.current = ctx
let cg = ctx.cgContext
let space = CGColorSpaceCreateDeviceRGB()

func rgb(_ hex: UInt32, _ alpha: CGFloat = 1) -> CGColor {
    CGColor(red: CGFloat((hex >> 16) & 0xFF) / 255, green: CGFloat((hex >> 8) & 0xFF) / 255,
            blue: CGFloat(hex & 0xFF) / 255, alpha: alpha)
}
func gradient(_ colors: [CGColor], _ stops: [CGFloat]) -> CGGradient {
    CGGradient(colorsSpace: space, colors: colors as CFArray, locations: stops)!
}
// The same numbers every time, so the icon never changes between builds.
var seed: UInt64 = 20261214
func rnd() -> CGFloat {
    seed = (seed * 16807) % 2147483647
    return CGFloat(seed) / 2147483647
}

// The macOS icon grid: an 824 pt rounded square centered in 1024, with a soft shadow.
let box = CGRect(x: 100, y: 100, width: 824, height: 824)
let shape = CGPath(roundedRect: box, cornerWidth: 185, cornerHeight: 185, transform: nil)
cg.saveGState()
cg.setShadow(offset: CGSize(width: 0, height: -10), blur: 26, color: rgb(0x000000, 0.32))
cg.addPath(shape)
cg.setFillColor(rgb(0x3A9AE6))
cg.fillPath()
cg.restoreGState()

cg.saveGState()
cg.addPath(shape)
cg.clip()

// Light in the middle, deep blue at the edges, and every other ray of 40 a little lighter.
let center = CGPoint(x: 512, y: 512)
cg.drawRadialGradient(gradient([rgb(0xA6E6FF), rgb(0x47A6EE), rgb(0x1A49A8)], [0, 0.42, 1]), startCenter: center,
                      startRadius: 0, endCenter: center, endRadius: 640, options: [.drawsAfterEndLocation])
for i in stride(from: 0, to: 40, by: 2) {
    let a = CGFloat(i) / 40 * 2 * .pi, b = CGFloat(i + 1) / 40 * 2 * .pi
    cg.move(to: center)
    cg.addLine(to: CGPoint(x: 512 + 900 * cos(a), y: 512 + 900 * sin(a)))
    cg.addLine(to: CGPoint(x: 512 + 900 * cos(b), y: 512 + 900 * sin(b)))
    cg.closePath()
}
cg.setFillColor(rgb(0xFFFFFF, 0.09))
cg.fillPath()

// The donut, tipped a little towards you: drawn round about (0, 0), then turned and squashed into place.
let R: CGFloat = 318
let hole = R * 0.34
func ring(_ outer: CGFloat, _ inner: CGFloat) -> CGPath {
    let p = CGMutablePath()
    p.addEllipse(in: CGRect(x: -outer, y: -outer, width: 2 * outer, height: 2 * outer))
    p.addEllipse(in: CGRect(x: -inner, y: -inner, width: 2 * inner, height: 2 * inner))
    return p
}
cg.translateBy(x: 512, y: 500)
cg.rotate(by: 16 * .pi / 180)
cg.scaleBy(x: 1, y: 0.88)

// Its shadow, then the dough: darker round the hole and the outside, lit across the top.
cg.saveGState()
cg.setShadow(offset: CGSize(width: 14, height: -30), blur: 40, color: rgb(0x000000, 0.4))
cg.addPath(ring(R, hole))
cg.setFillColor(rgb(0xC98443))
cg.fillPath(using: .evenOdd)
cg.restoreGState()
cg.saveGState()
cg.addPath(ring(R, hole))
cg.clip(using: .evenOdd)
cg.drawRadialGradient(gradient([rgb(0x8F4F24), rgb(0xC98443), rgb(0xF4BB78), rgb(0xDF9952), rgb(0xA9642F)],
                               [0.33, 0.45, 0.65, 0.86, 1]),
                      startCenter: .zero, startRadius: 0, endCenter: .zero, endRadius: R, options: [])
cg.drawLinearGradient(gradient([rgb(0xFFFFFF, 0.28), rgb(0xFFFFFF, 0), rgb(0x000000, 0.28)], [0, 0.5, 1]),
                      start: CGPoint(x: -R, y: R), end: CGPoint(x: R, y: -R), options: [])
cg.restoreGState()

// The icing: a wavy ring with drips over its outer edge, thick enough to cast a darker edge on the dough.
let drips: [(CGFloat, CGFloat, CGFloat)] = [(0.35, 24, 0.09), (1.2, 16, 0.07), (1.95, 27, 0.1), (2.75, 15, 0.06),
                                            (3.5, 22, 0.08), (4.35, 18, 0.07), (5.05, 25, 0.1), (5.8, 13, 0.06)]
func outer(_ t: CGFloat) -> CGFloat {
    var r = R * 0.86 * (1 + 0.028 * sin(5 * t + 0.6) + 0.018 * sin(8 * t + 2.1) + 0.01 * sin(13 * t + 0.4))
    for (a, h, w) in drips {
        let d = min(abs(t - a), 2 * .pi - abs(t - a))
        r += h * exp(-((d / w) * (d / w)))
    }
    return r
}
func inner(_ t: CGFloat) -> CGFloat { R * 0.45 * (1 + 0.05 * sin(4 * t + 1.3) + 0.03 * sin(9 * t + 0.2)) }
let icing = CGMutablePath()
for radius in [outer, inner] {
    for i in 0...240 {
        let t = CGFloat(i) / 240 * 2 * .pi
        let p = CGPoint(x: radius(t) * cos(t), y: radius(t) * sin(t))
        if i == 0 { icing.move(to: p) } else { icing.addLine(to: p) }
    }
    icing.closeSubpath()
}
cg.saveGState()
cg.translateBy(x: 5, y: -9)
cg.addPath(icing)
cg.setFillColor(rgb(0xA8285F, 0.55))
cg.fillPath(using: .evenOdd)
cg.restoreGState()
cg.saveGState()
cg.addPath(icing)
cg.clip(using: .evenOdd)
cg.drawLinearGradient(gradient([rgb(0xFFC2DE), rgb(0xFF80B9), rgb(0xE2478C)], [0, 0.45, 1]),
                      start: CGPoint(x: -R, y: R), end: CGPoint(x: R, y: -R), options: [])
cg.restoreGState()

// Shine on the icing: a soft band and a sharp line at the top left, and a little on the hole's far edge.
func arc(_ r: CGFloat, _ from: CGFloat, _ to: CGFloat, _ width: CGFloat, _ alpha: CGFloat, blur: CGFloat = 0) {
    cg.saveGState()
    if blur > 0 { cg.setShadow(offset: .zero, blur: blur, color: rgb(0xFFFFFF, alpha)) }
    cg.addArc(center: .zero, radius: r, startAngle: from * .pi / 180, endAngle: to * .pi / 180, clockwise: false)
    cg.setStrokeColor(rgb(0xFFFFFF, alpha))
    cg.setLineWidth(width)
    cg.setLineCap(.round)
    cg.strokePath()
    cg.restoreGState()
}
arc(R * 0.70, 85, 165, 22, 0.22, blur: 18)
arc(R * 0.78, 108, 138, 9, 0.7)
arc(R * 0.52, 290, 335, 8, 0.3)

// Sprinkles in seven colors, each with a faint shadow, spread over the icing without touching.
let tones: [UInt32] = [0xFFFFFF, 0xFFD93D, 0x6FD3FF, 0x7EE8A1, 0xFF9B4A, 0xB48CFF, 0xFF5F7E]
var placed: [CGPoint] = []
var tries = 0
while placed.count < 64 && tries < 4000 {
    tries += 1
    let t = rnd() * 2 * .pi, u = rnd(), lo = inner(t) + 22, hi = outer(t) - 20
    if hi <= lo { continue }
    let r = (lo * lo + u * (hi * hi - lo * lo)).squareRoot()
    let p = CGPoint(x: r * cos(t), y: r * sin(t))
    if placed.contains(where: { hypot($0.x - p.x, $0.y - p.y) < 32 }) { continue }
    placed.append(p)
    let angle = rnd() * .pi, tone = tones[Int(rnd() * CGFloat(tones.count)) % tones.count]
    for (dx, dy, color) in [(CGFloat(1.5), CGFloat(-3), rgb(0x000000, 0.16)), (0, 0, rgb(tone))] {
        cg.saveGState()
        cg.translateBy(x: p.x + dx, y: p.y + dy)
        cg.rotate(by: angle)
        cg.addPath(CGPath(roundedRect: CGRect(x: -15, y: -5, width: 30, height: 10), cornerWidth: 5, cornerHeight: 5,
                          transform: nil))
        cg.setFillColor(color)
        cg.fillPath()
        cg.restoreGState()
    }
}
cg.restoreGState()

NSGraphicsContext.restoreGraphicsState()
guard let png = rep.representation(using: .png, properties: [:]) else {
    fputs("could not encode the PNG\n", stderr)
    exit(1)
}
do {
    try png.write(to: URL(fileURLWithPath: outPath))
} catch {
    fputs("could not write \(outPath): \(error)\n", stderr)
    exit(1)
}
