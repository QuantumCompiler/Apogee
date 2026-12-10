import Foundation

final class Canvas {
    private var shapes: [Shape] = []

    func add(_ shape: Shape) {
        shapes.append(shape)
    }

    func total() -> Double {
        var sum = 0.0
        for shape in shapes {
            sum += shape.area()
        }
        return sum
    }
}

actor Ledger {
    private let canvas: Canvas

    init(canvas: Canvas) {
        self.canvas = canvas
    }

    func record() -> Double {
        return canvas.total()
    }
}
