# -*- coding: utf-8 -*-
"""
Generate WordPet vocabulary header (vocab_data.h) and 12x12 Chinese bitmap font (cn_font12.h)
from Windows SimSun (embedded 12px bitmap strike = ultra crisp pixel Chinese!).
"""
import os
from PIL import Image, ImageFont, ImageDraw

OUT_DIR = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "WordPet")
os.makedirs(OUT_DIR, exist_ok=True)

# 150 curated high-frequency English words (CET-4 / everyday / tech / study core)
# Keep Chinese meaning concise (<= 6 chars) so 4 options fit cleanly on 160x128 screen!
VOCAB = [
    ("abandon", "v.", "放弃;抛弃"),
    ("ability", "n.", "能力;才能"),
    ("absorb", "v.", "吸收;理解"),
    ("abstract", "adj.", "抽象的"),
    ("abundant", "adj.", "丰富的"),
    ("academic", "adj.", "学术的"),
    ("accelerate", "v.", "加速;促进"),
    ("access", "n.", "通道;获取"),
    ("accomplish", "v.", "完成;实现"),
    ("accurate", "adj.", "精确的"),
    ("achieve", "v.", "达到;获得"),
    ("acknowledge", "v.", "承认;致谢"),
    ("acquire", "v.", "获得;学到"),
    ("adapt", "v.", "适应;改编"),
    ("adequate", "adj.", "足够的"),
    ("adjust", "v.", "调整;适应"),
    ("admire", "v.", "钦佩;欣赏"),
    ("advance", "v.", "前进;推进"),
    ("adventure", "n.", "冒险;奇遇"),
    ("advocate", "v.", "提倡;拥护"),
    ("affection", "n.", "喜爱;感情"),
    ("afford", "v.", "负担得起"),
    ("agile", "adj.", "敏捷的"),
    ("alert", "adj.", "警觉的"),
    ("allocate", "v.", "分配;拨给"),
    ("alter", "v.", "改变;改动"),
    ("ambition", "n.", "雄心;抱负"),
    ("analyze", "v.", "分析;解析"),
    ("ancient", "adj.", "古老的"),
    ("annual", "adj.", "每年的"),
    ("anticipate", "v.", "预期;期望"),
    ("anxious", "adj.", "焦虑的"),
    ("apparent", "adj.", "明显的"),
    ("appeal", "v.", "吸引;呼吁"),
    ("appetite", "n.", "食欲;胃口"),
    ("apply", "v.", "申请;应用"),
    ("appoint", "v.", "任命;约定"),
    ("appreciate", "v.", "欣赏;感激"),
    ("approach", "v.", "接近;方法"),
    ("approve", "v.", "批准;赞成"),
    ("arbitrary", "adj.", "任意的"),
    ("arise", "v.", "出现;产生"),
    ("arouse", "v.", "唤起;激发"),
    ("arrange", "v.", "安排;整理"),
    ("artificial", "adj.", "人工的"),
    ("aspect", "n.", "方面;外貌"),
    ("assemble", "v.", "集合;组装"),
    ("assess", "v.", "评估;评定"),
    ("assign", "v.", "分配;指派"),
    ("assist", "v.", "协助;帮助"),
    ("associate", "v.", "联想;联系"),
    ("assume", "v.", "假设;承担"),
    ("assure", "v.", "保证;确信"),
    ("astonish", "v.", "使惊讶"),
    ("attach", "v.", "附上;依恋"),
    ("attain", "v.", "获得;达到"),
    ("attempt", "v.", "尝试;企图"),
    ("attitude", "n.", "态度;看法"),
    ("attract", "v.", "吸引"),
    ("attribute", "n.", "属性;归因"),
    ("authentic", "adj.", "真实的"),
    ("authority", "n.", "权威;当局"),
    ("automatic", "adj.", "自动的"),
    ("available", "adj.", "可用的"),
    ("average", "adj.", "平均的"),
    ("avoid", "v.", "避免;躲开"),
    ("aware", "adj.", "意识到的"),
    ("awesome", "adj.", "极好的"),
    ("balance", "n.", "平衡;余额"),
    ("banish", "v.", "放逐;消除"),
    ("barrier", "n.", "障碍;屏障"),
    ("behavior", "n.", "行为;举止"),
    ("benefit", "n.", "益处;利益"),
    ("beyond", "prep.", "超越;在彼"),
    ("blossom", "v.", "开花;兴旺"),
    ("boost", "v.", "促进;提升"),
    ("boundary", "n.", "边界;分界"),
    ("breeze", "n.", "微风;轻风"),
    ("brilliant", "adj.", "杰出的"),
    ("budget", "n.", "预算"),
    ("burden", "n.", "负担;重担"),
    ("calculate", "v.", "计算;估算"),
    ("campaign", "n.", "运动;战役"),
    ("candidate", "n.", "候选人"),
    ("capable", "adj.", "有能力的"),
    ("capacity", "n.", "容量;能力"),
    ("capture", "v.", "捕获;夺取"),
    ("casual", "adj.", "随意的"),
    ("category", "n.", "类别;范畴"),
    ("cautious", "adj.", "谨慎的"),
    ("celebrate", "v.", "庆祝"),
    ("challenge", "n.", "挑战"),
    ("champion", "n.", "冠军;拥护"),
    ("character", "n.", "性格;角色"),
    ("charity", "n.", "慈善;仁爱"),
    ("cherish", "v.", "珍惜;珍爱"),
    ("circuit", "n.", "电路;巡回"),
    ("circulate", "v.", "循环;流通"),
    ("clarify", "v.", "澄清;阐明"),
    ("classic", "adj.", "经典的"),
    ("climate", "n.", "气候;风气"),
    ("collapse", "v.", "倒塌;崩溃"),
    ("combine", "v.", "结合;联合"),
    ("comfort", "n.", "安慰;舒适"),
    ("command", "v.", "命令;掌握"),
    ("commit", "v.", "承诺;投入"),
    ("compact", "adj.", "紧凑的"),
    ("companion", "n.", "同伴;伙伴"),
    ("compare", "v.", "比较;对比"),
    ("compel", "v.", "强迫;迫使"),
    ("compete", "v.", "竞争;比赛"),
    ("compile", "v.", "编译;汇编"),
    ("complex", "adj.", "复杂的"),
    ("compose", "v.", "组成;创作"),
    ("comprehend", "v.", "理解;领会"),
    ("conceal", "v.", "隐藏;隐瞒"),
    ("concentrate", "v.", "专注;集中"),
    ("concept", "n.", "概念;观念"),
    ("concern", "n.", "关心;担忧"),
    ("conclude", "v.", "总结;结束"),
    ("concrete", "adj.", "具体的"),
    ("conduct", "v.", "引导;实施"),
    ("confident", "adj.", "自信的"),
    ("confirm", "v.", "确认;证实"),
    ("conflict", "n.", "冲突;矛盾"),
    ("confront", "v.", "面对;对抗"),
    ("confuse", "v.", "使困惑"),
    ("connect", "v.", "连接;联系"),
    ("conquer", "v.", "征服;克服"),
    ("conscious", "adj.", "有意识的"),
    ("consent", "n.", "同意;赞成"),
    ("conserve", "v.", "保护;节约"),
    ("consider", "v.", "考虑;认为"),
    ("consist", "v.", "由组成"),
    ("constant", "adj.", "持续的"),
    ("construct", "v.", "建造;构建"),
    ("consult", "v.", "咨询;请教"),
    ("consume", "v.", "消耗;消费"),
    ("contact", "n.", "接触;联系"),
    ("contain", "v.", "包含;容纳"),
    ("context", "n.", "语境;背景"),
    ("continue", "v.", "继续;延续"),
    ("contrast", "n.", "对比;差异"),
    ("contribute", "v.", "贡献;促成"),
    ("convert", "v.", "转换;转变"),
    ("convince", "v.", "使信服"),
    ("cooperate", "v.", "合作;配合"),
    ("courage", "n.", "勇气;胆量"),
    ("create", "v.", "创造;创作"),
    ("crucial", "adj.", "关键的"),
    ("curious", "adj.", "好奇的"),
    ("decade", "n.", "十年"),
    ("declare", "v.", "宣布;声明"),
    ("decline", "v.", "下降;婉拒"),
    ("dedicate", "v.", "奉献;专注"),
    ("defend", "v.", "保卫;辩护"),
    ("define", "v.", "定义;界定"),
    ("delicate", "adj.", "精致的"),
    ("deliver", "v.", "递送;发表"),
    ("demand", "n.", "需求;要求"),
]

# All Chinese UI strings used in the firmware
UI_STRINGS = [
    "词宠", "小喵", "词蛋", "幼年小喵", "学霸喵", "魔法喵", "词圣喵",
    "背词", "闪卡", "撸猫", "图鉴", "设置",
    "饱食", "心情", "经验", "等级", "连击", "小鱼干",
    "答对了", "答错了", "正确", "升级了", "进化了", "新形态",
    "认识", "不熟", "翻卡", "已掌握", "错词本", "全词库",
    "喂鱼干", "摸摸头", "猫薄荷", "鱼干不足", "好开心", "吃饱啦",
    "肚子饿了", "快背词喂我", "晚上好喵", "好困呀", "晚安喵",
    "好暖和喵", "有点凉喵", "一起背词吧", "你真棒喵", "继续加油",
    "错词强化", "已全掌握", "音效开", "音效关", "返回", "确认",
    "室温", "光照", "总答对", "最高连击", "当前模式", "清空存档",
    "按确认翻卡", "左认识右不熟", "按上下选答案", "确认投喂",
    "长按清空", "已重置", "词库", "个", "分", "次", "天", "黑", "亮",
    "太棒了", "别灰心", "再记一遍", "好舒服喵", "呼噜呼噜",
    "吃饱喝足", "元气满满", "正在孵蛋", "破壳而出",
    "喵", "呀", "啦", "哦", "吧", "呢", "的", "了", "中", "英", "词",
    "、", "，", "。", "！", "？", "：", "；", "（", "）", "—", "～",
]

# Collect all unique non-ASCII characters from VOCAB, UI_STRINGS, and all WordPet source files!
chars = set()
for _, _, cn in VOCAB:
    for ch in cn:
        if ord(ch) > 127:
            chars.add(ch)
for s in UI_STRINGS:
    for ch in s:
        if ord(ch) > 127:
            chars.add(ch)

for fname in os.listdir(OUT_DIR):
    if fname.endswith((".ino", ".h")) and fname != "cn_font12.h":
        with open(os.path.join(OUT_DIR, fname), "r", encoding="utf-8") as sf:
            for ch in sf.read():
                if ord(ch) > 127:
                    chars.add(ch)

sorted_chars = sorted(chars, key=lambda c: ord(c))
print(f"Total words: {len(VOCAB)}, Unique Chinese glyphs: {len(sorted_chars)}")

# Render each glyph at 12x12 using SimSun (crisp embedded bitmap strike!)
font = ImageFont.truetype("C:/Windows/Fonts/simsun.ttc", 12)

def render_glyph_12x12(ch):
    # Render in 1-bit mode so FreeType uses SimSun's crisp embedded 12px bitmap strike.
    # SimSun 12px sits in x=[0..10], y=[1..12] (row 0 is blank ascender padding).
    img = Image.new("1", (20, 20), 0)
    draw = ImageDraw.Draw(img)
    draw.text((0, 0), ch, font=font, fill=1)
    bbox = img.getbbox()
    y_off = 1
    if bbox:
        # Ensure zero vertical clipping even if a glyph uses y=0 or y>=13
        if bbox[1] < 1:
            y_off = 0
        elif bbox[3] > 13:
            y_off = bbox[3] - 12
        assert bbox[2] <= 12 and (bbox[3] - y_off) <= 12, f"Glyph {ch!r} clipped: bbox={bbox}, y_off={y_off}"
    rows = []
    for y in range(y_off, y_off + 12):
        bits = 0
        for x in range(12):
            if img.getpixel((x, y)):
                bits |= (1 << (11 - x))
        rows.append(bits)
    return rows

# Sanity check sample glyphs in console
for sample_ch in ("喵", "词", "经", "上"):
    sample = render_glyph_12x12(sample_ch)
    print(f"Sample 12x12 glyph '{sample_ch}':")
    for r in sample:
        print("  " + "".join("#" if (r >> (11 - x)) & 1 else "." for x in range(12)))

# Write cn_font12.h
font_h = os.path.join(OUT_DIR, "cn_font12.h")
with open(font_h, "w", encoding="utf-8") as f:
    f.write("#pragma once\n#include <stdint.h>\n#include <pgmspace.h>\n\n")
    f.write(f"static constexpr uint16_t CN_FONT_COUNT = {len(sorted_chars)};\n\n")
    f.write("struct CnGlyph12 {\n  uint16_t codepoint;\n  uint16_t rows[12]; // 12 bits MSB-aligned in lower 12 bits (bit 11 = left)\n};\n\n")
    f.write("static const CnGlyph12 CN_FONT_12[CN_FONT_COUNT] PROGMEM = {\n")
    for ch in sorted_chars:
        cp = ord(ch)
        rows = render_glyph_12x12(ch)
        hex_rows = ", ".join(f"0x{r:03X}" for r in rows)
        f.write(f"  {{0x{cp:04X}, {{{hex_rows}}}}}, // {ch}\n")
    f.write("};\n")

# Write vocab_data.h
vocab_h = os.path.join(OUT_DIR, "vocab_data.h")
with open(vocab_h, "w", encoding="utf-8") as f:
    f.write("#pragma once\n#include <stdint.h>\n\n")
    f.write(f"static constexpr uint16_t VOCAB_COUNT = {len(VOCAB)};\n\n")
    f.write("struct VocabWord {\n  const char* en;\n  const char* pos;\n  const char* cn;\n};\n\n")
    f.write("static const VocabWord VOCAB_LIST[VOCAB_COUNT] = {\n")
    for en, pos, cn in VOCAB:
        f.write(f'  {{"{en}", "{pos}", "{cn}"}},\n')
    f.write("};\n")

print(f"Wrote {font_h} ({os.path.getsize(font_h)} bytes)")
print(f"Wrote {vocab_h} ({os.path.getsize(vocab_h)} bytes)")
