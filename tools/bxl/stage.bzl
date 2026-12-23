def _stage_impl(ctx):
    return [DefaultInfo(default_output = ctx.actions.copied_dir(ctx.attrs.out, ctx.attrs.files))]

stage = rule(
    impl = _stage_impl,
    attrs = {
        "files": attrs.dict(attrs.string(), attrs.source()),
        "out": attrs.string(),
    },
)
