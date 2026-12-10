import Foundation

func report(on canvas: Canvas) -> String {
    let circle: Circle = Circle(radius: 2)
    canvas.add(circle)
    print(circle.describe())
    return String(canvas.total())
}
