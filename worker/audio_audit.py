#!/usr/bin/env python3
"""音源監査の解析。worker-python が1件ずつ別のプロセスで動かす。
しくみ、しきい値の根拠、受け渡しの決まりは docs/audio.md。"""
import argparse
import io
import json
import os
from pathlib import Path
import subprocess
import sys

import numpy as np

VERSION = "1"                # しきい値か手順を変えたら上げる。違うversionの特徴データは比べない
REFERENCE_HZ = 20000         # 帯域の監査基準
STEP_HZ = 100                # まとめる帯域の幅
TOP_HZ = 48000               # これより上は見ない
MAX_SECONDS = 3 * 3600
MAX_CHANNELS = 8
MIN_SECONDS = 3.0            # 判定に要る、音のある長さ
GATE_DB, GATE_FLOOR_DB = 40, -70   # 大きい所からこれ以上小さいか、これより小さいフレームは無音とみなす
SUPPORT = 0.10               # 音のあるフレームのうち、この割合以上で信号が見えれば「残っている」
FLOOR_DB, RELATIVE_DB = -112.0, -80.0   # 信号とみなす下限（100Hzごと）。絶対値と、1～4kHzとの差の高い方
UNSURE_DB = 6.0              # 下限をこれだけ上下させて、実効帯域の幅を出す
GAP = 5                      # つながった帯域とみなす隙間（100Hz単位）
DROP_DB = 18.0               # 遮断とみなす段差
EDGE_DB = 15.0               # 遮断のすぐ下の信号が、下限よりこれだけ大きいこと。弱ければ、自然な減衰と区別できない
CONSISTENT = 0.6             # 段差が同じ所にある区間の割合
NEAR_NYQUIST_HZ = 900        # Nyquistの近くは、サンプリングの前のフィルターと区別できない
BANDS = ((4000, 8000), (8000, 12000), (12000, 16000), (16000, 20000), (20000, 24000))
FORMATS = "mp3,matroska,webm,mov,mp4,m4a,3gp,3g2,mj2,aac,wav,w64,flac,ogg,aiff,caf,asf,ape,wv,tta,ac3,eac3"

# 校正の結果（docs/audio.md）。ステレオの12曲をCBRで圧縮したときの、遮断周波数の範囲。静かな曲では、違うkbpsでも同じ所で切れる。
REFERENCES = {
    "mp3": {64: [(10970, 11390)], 96: [(15230, 15500)], 128: [(16010, 16150), (16620, 16880)], 160: [(16010, 16170), (17330, 17570)],
            192: [(16010, 16140), (18730, 19050)], 256: [(15980, 16280), (19410, 19810)], 320: [(20080, 20550)]},
    "aac": {64: [(14450, 14620), (16560, 16770)], 96: [(15090, 15320), (16600, 16770)], 128: [(16520, 16760)], 192: [(19980, 20170)]},
    "vorbis": {96: [(16590, 16950)], 128: [(18920, 19180), (19460, 19800)]},
}

class AuditError(Exception):
    """利用者に見せる理由"""

def tool(name):
    return os.environ.get(name.upper(), name)

def probe(path):
    """音声ストリームの情報。平均ビットレートは、パケットの大きさの合計から求める。"""
    common = [tool("ffprobe"), "-v", "error", "-protocol_whitelist", "file", "-format_whitelist", FORMATS]
    source = ["-i", "file:" + str(path)]
    r = subprocess.run(common + ["-show_entries", "format=format_name,duration:stream=index,codec_type,codec_name,profile,sample_rate,channels,bits_per_raw_sample,sample_fmt",
                                 "-of", "json"] + source, stdin=subprocess.DEVNULL, capture_output=True)
    try:
        info = json.loads(r.stdout)
    except ValueError:
        info = {}
    if r.returncode or not info.get("format"):
        raise AuditError("音源として読めません（対応していない形式か、壊れています）")
    streams = [s for s in info.get("streams", []) if s.get("codec_type") == "audio"]
    if not streams:
        raise AuditError("音声が入っていません")
    s = streams[0]
    rate, channels = int(s.get("sample_rate") or 0), int(s.get("channels") or 0)
    if not 8000 <= rate <= 768000 or not 1 <= channels <= MAX_CHANNELS:
        raise AuditError(f"対応していない音声です（{rate}Hz、{channels}ch）")
    r = subprocess.Popen(common + ["-select_streams", str(s["index"]), "-show_entries", "packet=size", "-of", "csv=p=0"] + source,
                         stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    size = sum(int(v) for v in (line.strip().strip(",") for line in r.stdout) if v.isdigit())
    r.wait()
    return {"container": info["format"].get("format_name", ""), "codec": s.get("codec_name", ""), "profile": s.get("profile") or "", "index": s["index"],
            "sample_rate_hz": rate, "channels": channels, "audio_streams": len(streams), "packet_bytes": size}

def decode(path, info):
    """float32の (サンプル, ch) を、少しずつ返す。最後に読めなかった所があれば例外ではなくFalseを返す。"""
    p = subprocess.Popen([tool("ffmpeg"), "-v", "error", "-nostdin", "-threads", "1", "-protocol_whitelist", "file,pipe", "-format_whitelist", FORMATS,
                          "-i", "file:" + str(path), "-map", f"0:{info['index']}", "-ar", str(info["sample_rate_hz"]), "-ac", str(info["channels"]),
                          "-c:a", "pcm_f32le", "-f", "f32le", "pipe:1"], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    import threading
    errors = []
    drain = threading.Thread(target=lambda: errors.append(p.stderr.read()), daemon=True)
    drain.start()
    width = 4 * info["channels"]
    try:
        while data := p.stdout.read(width * (1 << 18)):
            usable = len(data) // width * width
            yield np.nan_to_num(np.frombuffer(data[:usable], "<f4").reshape(-1, info["channels"]), nan=0.0, posinf=0.0, neginf=0.0)
    finally:
        p.kill() if p.poll() is None and sys.exc_info()[0] else None
        p.stdout.close()
        p.wait()
        drain.join()
    info["decode_errors"] = bool(p.returncode or (errors and errors[0].strip()))

class Peaks:
    """最大値、トゥルーピーク、平らに潰れた波形"""
    EDGE = 1024
    def __init__(self, rate, channels):
        self.up = 4 if rate <= 48000 else 2 if rate <= 96000 else 1
        self.keep = np.zeros((2 * self.EDGE, channels), np.float32)
        self.sample = self.true = self.square = 0.0
        self.over = self.count = 0
        self.flat = {}    # 平らな所の高さ（0.5%刻み） -> サンプル数

    def add(self, x):
        self.count += len(x)
        magnitude = np.abs(x)
        self.sample = max(self.sample, float(magnitude.max()))
        self.square += float(np.sum(np.square(x, dtype=np.float64)))
        self.over += int((magnitude > 1.0).sum())
        block = np.concatenate([self.keep, x])
        self.keep = block[-2 * self.EDGE:].copy()
        if self.up > 1:
            n = len(block)
            wide = np.fft.irfft(np.fft.rfft(block, axis=0), n * self.up, axis=0) * self.up
            inner = wide[self.EDGE * self.up:(n - self.EDGE) * self.up]
            self.true = max(self.true, float(np.abs(inner).max()) if len(inner) else 0.0)
        self.true = max(self.true, self.sample)
        # 4サンプル以上ほぼ同じ高さが続き、その入口か出口が角になっている所。低い音の丸い山は、角がないので数えない。
        for c in range(x.shape[1]):
            v = block[self.EDGE:, c]
            d = np.abs(np.diff(v))
            level = np.concatenate([[False], (d < 3.1e-5) & (np.abs(v[1:]) > 0.25), [False]])
            edges = np.flatnonzero(level[1:] != level[:-1])
            for a, b in zip(edges[::2], edges[1::2]):
                if b - a < 3 or max(d[a - 1] if a else 0, d[b] if b < len(d) else 0) < 0.003:
                    continue
                key = int(round(np.log(abs(float(v[a]))) * 200))
                self.flat[key] = self.flat.get(key, 0) + int(b - a + 1)

    def result(self):
        db = lambda v: round(20 * float(np.log10(v)), 2) if v > 0 else None
        flat = 0
        if self.flat:
            top = max(self.flat)    # いちばん高い所に揃っているものだけを数える
            flat = sum(n for k, n in self.flat.items() if k >= top - 2)
            if top < np.log(self.sample) * 200 - 20:   # 最大値より0.9dB以上低い平らな所は、潰れた跡とは言えない
                flat = 0
        rms = (self.square / max(1, self.count * self.keep.shape[1])) ** 0.5
        seconds = self.count
        return {"sample_peak_dbfs": db(self.sample), "true_peak_dbtp": db(self.true), "rms_dbfs": db(rms), "over_samples": self.over, "flat_samples": flat,
                "crest_db": round(20 * float(np.log10(self.true / rms)), 2) if rms > 0 else None, "samples": seconds}

def window_size(rate):
    n = 1024
    while n * 11.0 * 1.25 < rate:   # 1目盛りがおよそ12Hz以下になる2のべき
        n *= 2
    return n

def spectrogram(blocks, rate, channels, peaks):
    """各フレームの、100Hzごとの電力（dB）。電力は左右別々に求めて平均するので、逆相でも消えない。"""
    n = window_size(rate)
    hop = n // 2
    window = np.hanning(n + 1)[:-1].astype(np.float32)
    scale = 2.0 / (n * float(np.sum(window ** 2)) * channels)
    bins = min(int(rate / 2 // STEP_HZ), TOP_HZ // STEP_HZ)
    which = np.arange(n // 2 + 1) * rate / n
    starts = np.searchsorted(which, np.arange(bins + 1) * STEP_HZ)
    rest, out, total = np.zeros((0, channels), np.float32), [], 0
    for x in blocks:
        total += len(x)
        if total > MAX_SECONDS * rate:
            raise AuditError(f"{MAX_SECONDS // 3600}時間を超える音源は監査できません")
        peaks.add(x)
        x = np.concatenate([rest, x])
        count = max(0, (len(x) - n) // hop + 1)
        rest = x[count * hop:]
        for a in range(0, count, 256):
            b = min(count, a + 256)
            frames = np.lib.stride_tricks.sliding_window_view(x[a * hop:(b - 1) * hop + n], n, axis=0)[::hop]   # (フレーム, ch, n)
            f = np.fft.rfft(frames * window, axis=2)
            power = (f.real ** 2 + f.imag ** 2).sum(axis=1)
            power = np.add.reduceat(power[:, :starts[-1]], starts[:-1], axis=1) * scale
            out.append((10 * np.log10(power + 1e-16)).astype(np.float32))
    return (np.concatenate(out) if out else np.zeros((0, bins), np.float32)), hop / rate, total / rate

def mean_db(s, axis=0):
    return 10 * np.log10(np.mean(10.0 ** (s / 10), axis=axis) + 1e-16)

def level_db(s):
    return 10 * np.log10(np.sum(10.0 ** (s / 10), axis=-1) + 1e-16)

def gate(s):
    """音のあるフレーム"""
    if not len(s):
        return np.zeros(0, bool)
    level = level_db(s)
    return level > max(float(np.percentile(level, 95)) - GATE_DB, GATE_FLOOR_DB)

def span(s, lo, hi):
    return s[:, lo // STEP_HZ:hi // STEP_HZ]

def chunks(s, frame):
    """およそ1秒ごとの平均"""
    n = max(1, int(round(1 / frame)))
    return np.array([mean_db(s[i:i + n]) for i in range(0, len(s) - n // 2, n)]) if len(s) else s

def top_of(present):
    """下からつながっている帯域の上端（100Hz単位）。離れた所にある孤立した帯域は数えない。"""
    top = missing = 0
    started = False
    for i, p in enumerate(present):
        if p:
            started, missing, top = True, 0, i + 1
        elif started:
            missing += 1
            if missing > GAP:
                break
    return top

def steady_from(blocks, top):
    """音楽と連動せず一定のまま続く、上側の帯域の始まり（100Hz単位）。なければNone。"""
    if len(blocks) < 5 or top < 50:
        return None
    middle = mean_db(blocks[:, 10:40], axis=1)
    if np.std(middle) < 2:      # もとの音も一定なら、雑音かどうかを区別できない
        return None
    start = None
    for lo in range(top - 5, 40, -5):
        level = mean_db(blocks[:, lo:lo + 5], axis=1)
        slope = np.polyfit(middle, level, 1)[0]
        if np.percentile(level, 90) - np.percentile(level, 10) > 2.5 or abs(slope) > 0.15:
            break
        start = lo
    return start

def find_cutoff(s, blocks, rate, floor):
    """同じ周波数で急に途切れる所。(状態, 周波数, 段差, 揃っている割合)"""
    last = min(s.shape[1] - 4, int((rate / 2 - NEAR_NYQUIST_HZ) // STEP_HZ))
    def steps(spectrum):
        """fのすぐ下とすぐ上の平均の差"""
        sums = np.concatenate([[0], np.cumsum(spectrum)])
        f = np.arange(20, last)
        below = (sums[f - 2] - sums[f - 8]) / 6
        end = np.minimum(f + 8, len(spectrum))
        above = (sums[end] - sums[f + 2]) / (end - f - 2)
        return f, below - above, below, above
    if last <= 30:
        return "undetermined", None, None, None
    average = mean_db(s)
    f, drop, below, above = steps(average)
    # 段差の下に、下限より十分大きい信号がある所だけを見る
    usable = below > floor + EDGE_DB
    if not usable.any():
        return "undetermined", None, None, None
    best = int(np.argmax(np.where(usable, drop, -np.inf)))
    step, at = float(drop[best]), int(f[best])
    hit = []
    for b in blocks:
        _, d, low, _ = steps(b)
        near = slice(max(0, best - 6), best + 7)
        if low[best] > floor + EDGE_DB:
            k = int(np.argmax(d))
            hit.append(d[near].max() >= DROP_DB * 0.75 and abs(k - best) <= 6)
    share = float(np.mean(hit)) if hit else 0.0
    # 上側に信号が戻ってくるなら、遮断ではなく谷
    returns = len(average) > at + 10 and float(np.max(average[at + 8:last + 1], initial=-200)) > below[best] - DROP_DB * 0.6
    if step >= DROP_DB and share >= CONSISTENT and not returns and len(hit) >= 3:
        middle = (below[best] + above[best]) / 2
        i = next((i for i in range(max(1, at - 10), min(len(average), at + 11)) if average[i] < middle), at)
        part = (average[i - 1] - middle) / max(1e-6, average[i - 1] - average[i])
        return "detected", int(round((i - 0.5 + min(1.0, max(0.0, part))) * STEP_HZ)), round(step, 1), round(share, 2)
    if step >= DROP_DB * 0.7 and not returns:    # それらしい段差はあるが、足りないか、揃っていない
        return "undetermined", None, round(step, 1), round(share, 2)
    return "not_detected", None, None, None

def bandwidth(s, frame, rate):
    """残っている帯域と遮断。sは音のあるフレームだけ。"""
    blocks = chunks(s, frame)
    spectrum = mean_db(s)
    high = np.percentile(s, 100 * (1 - SUPPORT), axis=0)
    middle = float(mean_db(spectrum[10:40])) if len(spectrum) > 40 else float(spectrum.max())
    floor = max(FLOOR_DB, middle + RELATIVE_DB)
    smooth = np.convolve(np.pad(high, 1, mode="edge"), np.ones(3) / 3, mode="valid")
    tops = [top_of(smooth > floor + d) for d in (0, UNSURE_DB, -UNSURE_DB)]
    steady = steady_from(blocks, tops[0])
    state, hz, drop, share = find_cutoff(s, blocks, rate, floor)
    if steady:
        # 雑音の下に音楽が隠れている境目は、段差として見えにくい。雑音を除いた所の上端を実効とする
        tops = [min(t, steady) for t in tops]
    limit = rate / 2
    effective, low, top = (min(t * STEP_HZ, limit) for t in tops)
    if state == "detected":
        # 過半の区間で同じ所まで信号があるので、遮断の周波数をそのまま実効とする
        effective = min(hz, steady * STEP_HZ) if steady else hz
        low, top = effective, max(effective, min(top, hz + 300))
    if top >= limit - 300 and effective >= limit - 300:
        effective = top = limit
    return {"effective_hz": int(effective), "range_hz": [int(min(low, effective)), int(max(top, effective))], "steady_hz": steady * STEP_HZ if steady else None,
            "floor_dbfs": round(floor, 1), "cutoff": {"state": state, "hz": hz, "drop_db": drop, "consistency": share}}

def confidence(b, seconds):
    width = b["range_hz"][1] - b["range_hz"][0]
    if b["cutoff"]["state"] == "detected" and seconds >= 10:
        return "high"
    return "low" if width > 3000 or seconds < 10 else "medium" if width > 1000 or b["cutoff"]["state"] == "undetermined" else "high"

def reference_class(b, channels):
    """校正した圧縮条件のうち、遮断周波数が合うもの"""
    cut = b["cutoff"]
    if cut["state"] != "detected" or channels != 2:   # モノラルは、同じkbpsでも切れる所が違う
        return []
    return [{"codec": codec, "kbps": kbps} for codec, table in REFERENCES.items() for kbps, ranges in table.items() if any(lo <= cut["hz"] <= hi for lo, hi in ranges)]

def khz(hz):
    return f"{hz / 1000:.1f}".rstrip("0").rstrip(".") + "kHz"

def describe(result):
    """判定の名前、根拠、注意"""
    b, f, peak = result["bandwidth"], result["format"], result["peak"]
    reasons, warnings = [], []
    if f["audio_streams"] > 1:
        warnings.append(f"音声が{f['audio_streams']}本入っています。最初の1本だけを見ました")
    if f["decode_errors"]:
        warnings.append("読めない部分がありました。読めた所だけで判定しています")
    if "HE-AAC" in f["profile"]:
        warnings.append("HE-AACです。高域は圧縮時に捨てられ、再生時に作り直されたもので、元の音ではありません")
    if f["sample_rate_hz"] / 2 < REFERENCE_HZ:
        warnings.append(f"サンプリング周波数が{khz(f['sample_rate_hz'])}なので、{khz(f['sample_rate_hz'] / 2)}より上は記録できません")
    if peak["flat_samples"] >= max(20, peak["samples"] * 1e-6):
        warnings.append(f"波形の頭が平らに潰れた所があります（{peak['flat_samples']}サンプル）")
    if peak["over_samples"]:
        warnings.append(f"0dBFSを超えるサンプルが{peak['over_samples']}個あります。圧縮で波形が変わって超えることもあり、潰れているとは限りません")
    elif peak["true_peak_dbtp"] is not None and peak["true_peak_dbtp"] > 0:
        warnings.append(f"トゥルーピークが{peak['true_peak_dbtp']:+.1f}dBTPです。再生時に歪むことがあります")
    if b["state"] != "measured":
        reasons.append(f"音のある部分が{result['signal_seconds']:.1f}秒しかなく、判定できません")
        return "signal_short", reasons, warnings
    cut, effective = b["cutoff"], b["effective_hz"]
    if cut["state"] == "detected":
        reasons.append(f"{khz(cut['hz'])}で急に途切れています（段差{cut['drop_db']:.0f}dB、音のある区間の{cut['consistency'] * 100:.0f}%で同じ所）")
        if f["codec"] == "opus" and cut["hz"] >= REFERENCE_HZ - 1000:
            reasons.append("Opusは、ビットレートによらず20kHz付近までしか記録しません")
    elif cut["state"] == "undetermined":
        reasons.append("途切れのような段差はありますが、信号が弱いか区間ごとに揃わず、遮断とは決められません")
    else:
        reasons.append("急な途切れは見つかりません")
    if b["steady_hz"]:
        warnings.append(f"{khz(b['steady_hz'])}より上にあるのは、音楽と連動しない一定の雑音です。実効に数えていません")
    lo, hi = b["range_hz"]
    if hi - lo > 1000:
        reasons.append(f"高域が小さくて境目がはっきりせず、実効は{khz(lo)}～{khz(hi)}の幅があります")
    if effective >= REFERENCE_HZ - 500:
        return "good", reasons + [f"基準の{khz(REFERENCE_HZ)}まで信号が残っています"], warnings
    missing = f"基準の{khz(REFERENCE_HZ)}に対して、{khz(effective)}～{khz(REFERENCE_HZ)}に有意な信号がありません"
    if cut["state"] == "detected" or effective >= f["sample_rate_hz"] / 2 - 300:
        return "limited", reasons + [missing], warnings
    return "weak_high", reasons + [missing + "。もともと高域の少ない音か、削られたのかは区別できません"], warnings

def bands_of(s, rate):
    power = 10.0 ** (mean_db(s) / 10)
    total = power.sum()
    return [{"from_hz": lo, "to_hz": hi, "db": None if rate / 2 <= lo else round(10 * float(np.log10(power[lo // STEP_HZ:hi // STEP_HZ].sum() / total + 1e-16)), 1)} for lo, hi in BANDS]

def pack(s, frame, meta):
    """比較のときに、音源の代わりに受け取るデータ。0.6dB刻み。"""
    out = io.BytesIO()
    np.savez_compressed(out, s=np.clip(np.round((s + 140) / 0.6), 0, 255).astype(np.uint8), meta=np.frombuffer(json.dumps({"version": VERSION, "frame": frame} | meta).encode(), np.uint8))
    return out.getvalue()

def unpack(data):
    try:
        with np.load(io.BytesIO(data), allow_pickle=False) as z:
            s, meta = z["s"], json.loads(z["meta"].tobytes())
        if s.dtype != np.uint8 or s.ndim != 2 or meta["version"] != VERSION:
            raise ValueError
    except Exception as e:
        raise AuditError("比較に使うデータが合いません。監査をやり直してください") from e
    return s.astype(np.float32) * 0.6 - 140, meta

def audit(path):
    """1件の監査。(結果, 比較用のデータ)"""
    info = probe(path)
    rate, channels = info["sample_rate_hz"], info["channels"]
    peaks = Peaks(rate, channels)
    s, frame, seconds = spectrogram(decode(path, info), rate, channels, peaks)
    if not seconds:
        raise AuditError("音声を1サンプルも読めませんでした")
    size = info.pop("packet_bytes")
    info.pop("index")
    info |= {"bitrate_bps": int(round(size * 8 / seconds)) if size else None, "nyquist_hz": rate // 2, "duration_seconds": round(seconds, 2)}
    on = gate(s)
    heard = s[on]
    peak = peaks.result()
    result = {"analysis": "snowshell-audio-audit", "version": VERSION, "format": info, "signal_seconds": round(len(heard) * frame, 1),
              "signal_ratio": round(float(on.mean()), 3) if len(on) else 0.0, "peak": peak}
    b = {"state": "insufficient_signal", "effective_hz": None, "range_hz": None, "steady_hz": None, "floor_dbfs": None,
         "cutoff": {"state": "undetermined", "hz": None, "drop_db": None, "consistency": None}}
    spectrum, bands = None, [{"from_hz": lo, "to_hz": hi, "db": None} for lo, hi in BANDS]
    if len(heard) * frame >= MIN_SECONDS:
        b = {"state": "measured"} | bandwidth(heard, frame, rate)
        b["confidence"] = confidence(b, len(heard) * frame)
        b["equivalent_sample_rate_hz"] = 2 * b["effective_hz"]
        b["reference_percent"] = round(100 * min(1, b["effective_hz"] / REFERENCE_HZ))
        bands = bands_of(heard, rate)
        spectrum = {"step_hz": STEP_HZ, "db": [round(float(v), 1) for v in mean_db(heard)]}
    result |= {"bandwidth": b, "bands": bands, "reference_classes": reference_class(b, channels), "spectrum": spectrum}
    result["verdict"], result["reasons"], result["warnings"] = describe(result)
    result["parameters"] = {"reference_hz": REFERENCE_HZ, "window": "hann", "window_samples": window_size(rate), "overlap": 0.5, "step_hz": STEP_HZ, "gate_db": [GATE_DB, GATE_FLOOR_DB],
                            "support": SUPPORT, "floor_db": [FLOOR_DB, RELATIVE_DB], "cutoff_drop_db": DROP_DB, "cutoff_consistency": CONSISTENT}
    return result, pack(s, frame, {"rate": rate, "crest": peak["crest_db"], "flat": peak["flat_samples"], "samples": peak["samples"], "sbr": "HE-AAC" in info["profile"]})

# ---- 比較 ----

GRID = 0.05   # 位置合わせの刻み（秒）
SAME, MAYBE = 0.80, 0.55   # 一致度。SAME以上を同じ素材、MAYBE未満を別の素材とする

def grid(s, frame, seconds_step=GRID):
    """位置合わせに使う、300～6000Hzの24帯域の動き"""
    edges = np.unique(np.round(np.geomspace(3, min(60, s.shape[1]), 25)).astype(int))
    bands = np.stack([mean_db(s[:, a:b], axis=1) for a, b in zip(edges, edges[1:])], axis=1)
    bands = np.maximum(bands, bands.max() - 60)
    t = np.arange(0, len(s) * frame, seconds_step)
    bands = np.stack([np.interp(t, np.arange(len(s)) * frame, v) for v in bands.T], axis=1)
    return bands - bands.mean(axis=0)

def align(a, b):
    """bをaに重ねるずれ（秒。b側の先頭が、aの何秒目か）と一致度"""
    n = 1
    while n < len(a) + len(b):
        n *= 2
    def correlate(x, y):
        return np.fft.irfft((np.fft.rfft(x, n, axis=0) * np.conj(np.fft.rfft(y, n, axis=0))).sum(axis=1), n)
    lags = np.arange(-len(b) + 1, len(a))
    dot = correlate(a, b)[lags]
    ones = lambda x: np.ones((len(x), 1))
    ea = correlate((a ** 2).sum(axis=1, keepdims=True), ones(b))[lags]
    eb = correlate(ones(a), (b ** 2).sum(axis=1, keepdims=True))[lags]
    overlap = np.minimum(len(a), lags + len(b)) - np.maximum(0, lags)
    need = max(5 / GRID, 0.5 * min(len(a), len(b)))
    score = np.where(overlap >= need, dot / np.sqrt(np.maximum(ea * eb, 1e-9)), -1)
    k = int(np.argmax(score))
    shift = 0.0
    if 0 < k < len(score) - 1 and min(score[k - 1], score[k + 1]) > -1:
        bend = score[k - 1] - 2 * score[k] + score[k + 1]
        shift = 0.5 * (score[k - 1] - score[k + 1]) / bend if bend < 0 else 0.0
    return (lags[k] + shift) * GRID, float(score[k])

def pair(a, b):
    """2件の比較。winは0か1、同等は-1、決められなければNone。"""
    (sa, ma), (sb, mb) = a, b
    out = {"match": None, "offset_seconds": None, "gain_db": None, "win": None, "relation": "different", "reasons": [], "common": None, "high_band": None}
    if min(len(sa) * ma["frame"], len(sb) * mb["frame"]) < 5 or gate(sa).sum() * ma["frame"] < MIN_SECONDS or gate(sb).sum() * mb["frame"] < MIN_SECONDS:
        out["relation"] = "unknown"
        out["reasons"] = ["音のある部分が短すぎて、同じ素材かどうかを確かめられません"]
        return out
    offset, score = align(grid(sa, ma["frame"]), grid(sb, mb["frame"]))
    out |= {"match": round(score, 3)}
    if score < MAYBE:
        out["reasons"] = ["別の内容の音源です。帯域の数値だけを見比べてください"]
        return out
    if score < SAME:
        out |= {"relation": "unknown", "reasons": ["似ていますが、同じ素材とは言い切れません（別の版や編集の可能性）"]}
        return out
    out |= {"relation": "same", "offset_seconds": round(offset, 2)}
    # 両方に音がある共通の区間
    ia = np.arange(len(sa))
    ib = np.round((ia * ma["frame"] - offset) / mb["frame"]).astype(int)
    inside = (ib >= 0) & (ib < len(sb))
    ia, ib = ia[inside], ib[inside]
    both = gate(sa)[ia] & gate(sb)[ib]
    ca, cb = sa[ia[both]], sb[ib[both]]
    if len(ca) * ma["frame"] < MIN_SECONDS:
        out |= {"relation": "unknown", "reasons": ["重なる部分が短すぎて比べられません"]}
        return out
    gain = float(np.median(level_db(span(ca, 300, 4000)) - level_db(span(cb, 300, 4000))))
    xs = [bandwidth(ca, ma["frame"], ma["rate"]), bandwidth(cb + gain, ma["frame"], mb["rate"])]   # cbはaと同じ刻みで並べたもの
    out |= {"gain_db": round(gain, 1), "common": {"seconds": round(len(ca) * ma["frame"], 1), "effective_hz": [x["effective_hz"] for x in xs], "cutoff_hz": [x["cutoff"]["hz"] for x in xs]}}
    effective = [x["effective_hz"] for x in xs]
    # 両方に残っている帯域の形が違えば、別のマスター
    top = min(8000, min(effective))
    means = mean_db(ca), mean_db(cb + gain)
    edges = [int(v) for v in np.geomspace(300, max(top, 600), 13) // STEP_HZ]
    shape = [abs(float(mean_db(means[0][p:q]) - mean_db(means[1][p:q]))) for p, q in zip(edges, edges[1:]) if q > p]
    if max(shape) > 3:
        out["reasons"] = [f"同じ曲ですが、両方に残る帯域でも音のバランスが最大{max(shape):.1f}dB違います。別のマスターの可能性があり、優劣は決められません"]
        return out
    # 上端が同じでも高域の強さは違いうるので、両方に残る8kHz以上も比べる。dbは、aから見たbの強さ
    high = [(lo, min(hi, *effective)) for lo, hi in BANDS if lo >= 8000 and min(hi, *effective) - lo >= 500]
    if high:
        db, lo, hi = max(((float(mean_db(means[1][p // STEP_HZ:q // STEP_HZ]) - mean_db(means[0][p // STEP_HZ:q // STEP_HZ])), p, q) for p, q in high), key=lambda v: abs(v[0]))
        if abs(db) > 3:
            out["high_band"] = {"from_hz": lo, "to_hz": hi, "db": round(db, 1)}
    lower = int(effective[1] < effective[0])   # 実効が低い方
    upper = 1 - lower
    gap = effective[upper] - effective[lower]
    crest = [ma["crest"] or 0, mb["crest"] or 0]
    flat = [m["flat"] >= max(20, m["samples"] * 1e-6) for m in (ma, mb)]
    def damaged(x):   # xだけが、もう一方より明らかに潰れている
        return (flat[x] and not flat[1 - x]) or crest[x] < crest[1 - x] - 3
    if gap < 700:
        hurt = [x for x in (0, 1) if damaged(x)]
        if hurt:
            out["reasons"] = ["残っている帯域は同じくらいですが、一方の波形が潰れています", "優劣は帯域だけでは決められません"]
            return out
        same = f"共通の区間で、残っている帯域は同じくらいです（差{khz(gap)}）"
        if out["high_band"]:
            out["reasons"] = [same, "高域の強さが違うので、同等とはしません。優劣は帯域だけでは決められません"]
            return out
        out |= {"win": -1, "reasons": [same]}
        return out
    cut = xs[lower]["cutoff"]
    if cut["state"] != "detected":
        out["reasons"] = [f"実効に{khz(gap)}の差がありますが、低い方に明らかな遮断がありません。優劣は決められません"]
        return out
    if xs[upper]["steady_hz"] and xs[upper]["steady_hz"] <= cut["hz"] + 500:
        out["reasons"] = ["高い方の高域は一定の雑音です"]
        return out
    if (ma, mb)[upper]["sbr"]:
        out["reasons"] = ["高い方の高域は、HE-AACが再生時に作り直したものです。優劣は決められません"]
        return out
    reason = f"もう一方は{khz(cut['hz'])}で途切れ、こちらは{khz(effective[upper])}まで信号が残っています（共通の{out['common']['seconds']:.0f}秒で比較）"
    if damaged(upper):
        out["reasons"] = [reason.replace("もう一方", "片方").replace("こちら", "もう片方"), "ただし、高域が残る方は波形が潰れています。総合の優劣は決められません"]
        return out
    if out["high_band"] and (out["high_band"]["db"] < 0) == (upper == 1):
        out["reasons"] = [reason.replace("もう一方", "片方").replace("こちら", "もう片方"), "ただし、上まで残る方は、両方に残る高域が弱くなっています。総合の優劣は決められません"]
        return out
    out |= {"win": upper, "reasons": [reason]}
    return out

def compare(features):
    """複数の比較。同じ素材どうしをまとめ、その中で最も高域が残るものを選ぶ。"""
    n = len(features)
    pairs = {(i, j): pair(features[i], features[j]) for i in range(n) for j in range(i + 1, n)}
    group = list(range(n))
    for (i, j), p in pairs.items():
        if p["relation"] == "same":
            old, new = group[j], group[i]
            group = [new if g == old else g for g in group]
    def beats(i, j):
        """1:勝ち 0:同等 -1:負け None:未確定"""
        both = min(i, j), max(i, j)
        win = pairs[both]["win"]
        if pairs[both]["relation"] != "same" or win is None:
            return None
        return 0 if win < 0 else 1 if both[win] == i else -1
    items = []
    for i in range(n):
        mates = [j for j in range(n) if j != i and group[j] == group[i]]
        scores = {j: beats(i, j) for j in mates}
        if not mates:
            close = [p for (a, b), p in pairs.items() if i in (a, b) and p["relation"] == "unknown"]
            items.append({"state": "alone", "group": group[i], "reasons": close[0]["reasons"][:] if close else ["ほかに同じ素材の音源がありません"], "gain_db": 0.0})
            continue
        values = list(scores.values())
        if -1 in values:
            state, j = "behind", next(j for j in mates if scores[j] == -1)
        elif None in values:
            state, j = "undecided", next(j for j in mates if scores[j] is None)
        elif 1 in values:
            state, j = "best", next(j for j in mates if scores[j] == 1)
        else:
            state, j = "equal", mates[0]
        p = pairs[min(i, j), max(i, j)]
        reasons = p["reasons"][:]
        if state == "behind":
            common = p["common"]["effective_hz"]
            mine, other = (common if i < j else common[::-1])
            reasons = [f"こちらは{khz(mine)}まで、もう一方は{khz(other)}まで信号が残っています（共通の{p['common']['seconds']:.0f}秒で比較）"]
        if p["high_band"]:
            h = p["high_band"]
            db = -h["db"] if i < j else h["db"]
            reasons.append(f"こちらの{khz(h['from_hz'])}～{khz(h['to_hz'])}は、もう一方より{abs(db):.0f}dB{'強い' if db > 0 else '弱い'}です（音量を揃えて比較）")
        first = min(mates + [i])
        gain = 0.0 if i == first else pairs[first, i]["gain_db"] or 0.0
        items.append({"state": state, "group": group[i], "against": j, "reasons": reasons, "gain_db": gain})
    return {"analysis": "snowshell-audio-audit", "version": VERSION, "items": items, "pairs": [{"a": i, "b": j} | p for (i, j), p in pairs.items()]}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("files", nargs="+", type=Path)
    args = ap.parse_args()
    done = [audit(p) for p in args.files]
    out = {"results": [{"file": p.name} | r for p, (r, _) in zip(args.files, done)]}
    if len(done) > 1:
        out["comparison"] = compare([unpack(f) for _, f in done])
    print(json.dumps(out, ensure_ascii=False, indent=1))

if __name__ == "__main__":
    main()
