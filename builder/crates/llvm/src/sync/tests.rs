use super::*;

#[test]
fn only_a_full_d_lane_passes_the_low_half_through() {
    let mut f = Function::new(0x8000_2000);
    let b = f.start;
    let v = f.push(b, Op::Get(Loc::V(8)));
    let lanes = f.push(b, Op::Bitcast(mir::Type::Vec(4, mir::Elem::I32), v));
    let s = f.push(b, Op::Extract(lanes, 0));
    let x = f.push(b, Op::Const { ty: mir::Type::I32, value: 1 });
    let inserted = f.push(b, Op::Insert(lanes, 0, x));
    let d = f.push(b, Op::Extract(v, 0));
    let restored = f.push(b, Op::Insert(v, 0, d));
    f.terminate(b, Term::Return);
    f.verify().unwrap();
    assert_eq!(whole(&f, s), s, "narrow extract");
    assert_eq!(whole(&f, inserted), inserted, "narrow insert");
    assert_eq!(whole(&f, restored), v);
}
