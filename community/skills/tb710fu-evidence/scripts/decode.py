"""Offline marker reader. No device access, file input or network."""
import argparse

MIDDLE = [
    dict(G="观察线程取样时 IRQ 允许", R="观察线程取样时 IRQ 不允许"),
    dict(G="计数已有变化", W="非零且未变", M="两次早期取样均为零"),
    dict(C="首次截止时间已算出", R="登记等待的返回值异常",
         M="阻塞返回值非正常超时", G="首次正常超时返回"),
    dict(R="进入异常格式化前的路径"),
    dict(M="锁类词", C="中断或 IPI 类词", Y="计时或超时类词",
         R="异常或访存类词", G="断言类词", W="其他词"),
]
RIGHT = [
    dict(Y="准备创建观察线程", R="创建失败", W="观察线程已运行"),
    dict(W="首次正常超时后的刷新"), dict(W="第六次正常超时后的刷新"),
    dict(W="进入 IORTC 发布"), dict(W="发布重载已返回"),
    dict(W="获取通知锁前"), dict(W="获取通知锁后"),
    dict(W="通知睡眠调用前", M="通知睡眠调用后"),
    dict(G="等待函数已返回", M="日历初始化已返回"),
]


def decode(run, middle, right):
    if run not in ("50457174522", "50463561895"):
        raise ValueError("不支持该版本，请查版本图例")
    if not right or len(right) != 9:
        raise ValueError("右组必须逐格填写 9 位，空位用点，看不清用问号")
    if run == "50457174522" and middle is not None:
        raise ValueError("这版没有中央窄格")
    if run == "50463561895" and (not middle or len(middle) != 5):
        raise ValueError("本版还须逐格填写 5 位中央窄格")
    lines = []
    for group, values, table in (("中央", middle or "", MIDDLE), ("右组", right, RIGHT)):
        for n, (v, meanings) in enumerate(zip(values, table), 1):
            if v not in "GMCWRY.?":
                raise ValueError("仅接受 G绿 M紫红 C青 W白 R红 Y黄 .空 ?不明")
            if v == ".":
                meaning = "该帧未亮"
            elif v == "?":
                meaning = "无法判断"
            elif v in meanings:
                meaning = meanings[v]
            elif group == "右组" and n < 9 and v in "GM":
                meaning = "早期底色或未重绘，结合相邻帧"
            else:
                meaning = "颜色与位置不符，需复核原图"
            lines.append(f"{group} {n}  {meaning}")
    if middle and middle[4] not in ".?" and middle[3] != "R":
        lines.append("异常类别缺少入口红格，请复核遮挡或误读")
    lines.append("仅复核可见标记。计数为零不能证明计时器故障，缺格不能排除异常。")
    return lines


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="只读判色。G绿 M紫红 C青 W白 R红 Y黄 .空 ?不明")
    parser.add_argument("run")
    parser.add_argument("--middle")
    parser.add_argument("--right", required=True)
    args = parser.parse_args()
    try:
        print("\n".join(decode(args.run, args.middle, args.right)))
    except ValueError as exc:
        parser.error(str(exc))
