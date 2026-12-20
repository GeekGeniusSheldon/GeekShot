//! Convert an authored LSMESH1 file into one shape of a local, decompressed BFRES.
use std::{env, error::Error, fs};

fn main() -> Result<(), Box<dyn Error>> {
    let args: Vec<_> = env::args_os().skip(1).collect();
    let [template, mesh, shape, output] = args.as_slice() else {
        return Err("usage: mesh-tool TEMPLATE MESH SHAPE OUTPUT".into());
    };
    let model = content::assets::bfres::static_mesh(
        &fs::read(template)?,
        &fs::read(mesh)?,
        shape.to_str().ok_or("invalid shape name")?,
    )?;
    fs::write(output, model)?;
    Ok(())
}
