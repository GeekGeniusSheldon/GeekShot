#![allow(dead_code)]

#[path = "../../../builder/crates/build-assets/src/prompts/faces.rs"]
mod faces;

fn main() {
    let (scale, left, top) = (1.1136, 131.3, 462.6);
    for name in faces::all_faces() {
        let Some(parts) = faces::parts(name) else { continue };
        for (input, (x, y, radius)) in parts.points {
            let style = if input.contains("paddle") { 2 } else { u8::from(radius == 0.0) };
            println!("{name} {input} {} {} {} {style}", x * scale + left, y * scale + top, radius * scale);
        }
        for (x0, y0, x1, y1) in parts.boxes.into_iter().take(8) {
            println!(
                "{name} keep {} {} {} {}",
                x0 * scale + left,
                y0 * scale + top,
                x1 * scale + left,
                y1 * scale + top
            );
        }
    }
}
