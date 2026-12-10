struct Circle: Shape {
    let radius: Double

    init(radius: Double) {
        self.radius = radius
    }

    var name: String { "circle" }

    func area() -> Double {
        return Double.pi * radius * radius
    }
}
