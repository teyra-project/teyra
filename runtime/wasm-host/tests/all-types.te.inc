fn verify(): Result<null, string> {
    const big: u64 = 18446744073709551615;
    const d = new Dimensions {
        x: -1, y: -123456789, scale: f32(1.5), radius: 0.125, large: big, label: "Привет 🪐", visible: true
    };
    const typed = _getDimensions(_putDimensions(d)?)?;
    if typed.x != d.x || typed.y != d.y || typed.scale != d.scale || typed.radius != d.radius ||
        typed.large != big || typed.label != d.label || !typed.visible { return Err("record"); }
    const messages: Result<WitTuple, State>[] = [
        Ok(new WitTuple { item0: "hello", item1: 42 }), Err(State.Idle), Err(State.Active(d))
    ];
    const decoded = _getMessages(_putMessages(messages)?)?;
    if decoded.length != 3 { return Err("list length"); }
    match &decoded[0] {
        Ok(t) => { if t.item1 != 42 || t.item0 != "hello" { return Err("tuple"); } },
        _ => { return Err("result ok"); }
    }
    match &decoded[2] {
        Err(e) => {
            match &e {
                State.Active(item) => { if item.large != big { return Err("variant record"); } },
                _ => { return Err("variant"); }
            }
        },
        _ => { return Err("result err"); }
    }
    const optional = Nested.Some(WitOption.None);
    const decodedOption = _getNested(_putNested(optional)?)?;
    match &decodedOption {
        Nested.Some(o) => {
            match &o { WitOption.None => {}, _ => { return Err("inner option"); } }
        },
        _ => { return Err("outer option"); }
    }
    const bits = new Permissions { write: true };
    const perms = _getPermissions(_putPermissions(bits)?)?;
    if !perms.write || perms.read || perms.delete { return Err("flags"); }
    match _getMode(_putMode(Mode.Dark)?)? { Mode.Dark => {}, _ => { return Err("enum"); } }
    const inf = 1.0 / 0.0;
    if isFinite(_getF64(_putF64(inf)?)?) || !isNaN(_getF64(_putF64(0.0/0.0)?)?) { return Err("IEEE 754"); }
    match _getI8(Json.Number("-129")) { Err(_) => {}, _ => { return Err("i8 overflow"); } }
    match _getU64(Json.Number("18446744073709551616")) { Err(_) => {}, _ => { return Err("u64 overflow"); } }
    match _getDimensions(Json.Object([])) { Err(_) => {}, _ => { return Err("missing fields"); } }
    return Ok(null);
}
fn main(): int => match verify() {
    Ok(_) => 0,
    Err(problem) => { panic(problem); }
};
