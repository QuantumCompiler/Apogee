protocol Shape {
    var name: String { get }
    func area() -> Double
}

extension Shape {
    func describe() -> String {
        return "\(name): \(area())"
    }
}

enum Unit {
    case metres
    case feet
}
