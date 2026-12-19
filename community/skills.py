"""Install or check only the three reviewed project skill folders. No device commands."""
import argparse
import runpy
from pathlib import Path

SOURCE = Path(__file__).resolve().parent / "skills"
FILES = {
    "tb710fu-port": ("SKILL.md", "agents/openai.yaml", "references/preflight.md"),
    "tb710fu-touch": ("SKILL.md", "agents/openai.yaml"),
    "tb710fu-evidence": ("SKILL.md", "agents/openai.yaml",
                         "references/markers.md", "scripts/decode.py"),
}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def catalog(root):
    output = {}
    for name, paths in FILES.items():
        folder = root / name
        require(folder.is_dir() and not folder.is_symlink(), f"缺少独立目录 {name}")
        for entry in folder.rglob("*"):
            require(not entry.is_symlink() and entry.resolve().is_relative_to(folder.resolve()),
                    f"{name} 存在外部链接")
            if entry.is_file():
                require(entry.relative_to(folder).as_posix() in paths, f"{name} 有未列出的文件")
        for rel in paths:
            f = folder / rel
            data = f.read_bytes()
            body = data.decode("utf8").replace("\r\n", "\n")
            require(bool(body.strip()), f"{name} 存在空文件")
            if rel == "SKILL.md":
                require(body.startswith(f"---\nname: {name}\ndescription: ") and "\n---\n" in body,
                        f"{name} 元数据异常")
            output[(name, rel)] = data
    return output


def offline_test():
    decode = runpy.run_path(str(SOURCE / "tb710fu-evidence/scripts/decode.py"))["decode"]
    current = "50463561895"
    earlier = "50457174522"
    right = "WGGWWWWW."
    lines = decode(current, "GMC..", right)
    require(len(lines) == 15 and "均为零" in lines[1] and "截止时间" in lines[2]
            and "通知睡眠调用前" in lines[12], "最新观测样例不匹配")
    require(len(decode(earlier, None, right)) == 10, "旧版位置数不符")
    require("无法判断" in decode(current, "?????", right)[0], "遮挡处理失败")
    for record in ((earlier, "GMC..", right), (current, None, right),
                   (current, "GMC..", "G"), (current, "GXC..", right),
                   ("unknown", None, right)):
        try:
            decode(*record)
        except ValueError:
            continue
        raise ValueError("未拒绝不适用的证据")


def main():
    p = argparse.ArgumentParser(description="TB710FU 项目技能管理，无设备访问")
    p.add_argument("action", choices=("test", "install", "check"))
    p.add_argument("--root", type=Path)
    args = p.parse_args()
    source = catalog(SOURCE)
    offline_test()
    if args.action == "test":
        print("PASS 3 skills / 8 offline cases / no device access")
        return
    require(args.root is not None, "请明确指定 --root 技能目录")
    root = args.root.expanduser().resolve()
    require(not root.is_relative_to(SOURCE.resolve()), "不能把仓库源文件夹当成已安装副本")
    if args.action == "install":
        require(not any((root / name).exists() or (root / name).is_symlink() for name in FILES),
                "同名目录已存在，停止且不覆盖。请先运行 check")
        root.mkdir(parents=True, exist_ok=True)
        for name in FILES:
            (root / name).mkdir()
        for (name, rel), data in source.items():
            dest = root / name / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            with dest.open("xb") as stream:
                stream.write(data)
    require(catalog(root) == source, "技能副本不一致，停止")
    print("INSTALL_MATCH_OFFLINE_ONLY")
    print("仅确认文件一致。仍需在客户端启用、复核机主授权和本轮全部条件。")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as error:
        raise SystemExit(f"STOP  {error}")
