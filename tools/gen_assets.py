"""Generate WordPet's vocabulary and 12×12 SimSun bitmap headers."""

import random
import string
from collections import defaultdict
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


OUT_DIR = Path(__file__).resolve().parents[1] / "WordPet"
FONT_PATH = Path("C:/Windows/Fonts/simsun.ttc")
SEED = 2026
POS_IDS = {"n": 0, "v": 1, "adj": 2, "adv": 3, "prep": 4}
POS_NAMES = ("POS_NOUN", "POS_VERB", "POS_ADJ", "POS_ADV", "POS_OTHER")

# Each row gives English, POS code, button gloss, and an optional flashcard gloss.
# Use an alternate full gloss only when it fits on one line and teaches another sense.
VOCAB_ROWS = """
abandon v 放弃 放弃;抛弃
ability n 能力
about prep 关于
above prep 在上方
absent adj 缺席的
absorb v 吸收 吸收;理解
abstract adj 抽象的
academic adj 学术的
accept v 接受
access n 访问权限 访问权限;通道
accident n 事故
account n 账户 账户;叙述
accurate adj 精确的
achieve v 达成
across prep 横过
active adj 积极的
activity n 活动
adapt v 适应 适应;改编
add v 添加
address n 地址
adjust v 调整
admire v 钦佩
adult n 成年人
advantage n 优势
adventure n 冒险 冒险;奇遇
advice n 建议
afford v 负担得起
against prep 反对 与…相对
almost adv 几乎
along prep 沿着
already adv 已经
always adv 总是
analyze v 分析
ancient adj 古老的
animal n 动物
anxious adj 焦虑的
apple n 苹果
apply v 申请 申请;应用
arrange v 安排 安排;整理
arrive v 到达
attitude n 态度
autumn n 秋天
available adj 可用的
avoid v 避免
aware adj 意识到的

balance n 平衡 平衡;余额
bank n 银行 银行;河岸
barrier n 障碍 障碍;屏障
basic adj 基本的
beach n 海滩
beautiful adj 美丽的
become v 成为
before prep 在前面 在…之前
begin v 开始
behavior n 行为 行为;举止
behind prep 在后面
believe v 相信
below prep 在下方
beneath prep 在正下方
benefit n 益处
beside prep 在旁边
between prep 在两者间
beyond prep 超出 超出…范围
bicycle n 自行车
bird n 鸟
bitter adj 苦的
borrow v 借入
bottle n 瓶子
branch n 树枝 树枝;分支
bread n 面包
break v 打破 打破;弄坏
bridge n 桥梁
brilliant adj 杰出的 杰出的;明亮的
bring v 带来
budget n 预算
busy adj 忙碌的

call v 呼叫 呼叫;打电话
calm adj 平静的
camera n 相机
campaign n 宣传活动 宣传活动;战役
capital n 首都 首都;资本
careful adj 小心的
carry v 携带
catch v 抓住 抓住;赶上
cause n 原因 原因;事业
celebrate v 庆祝
center n 中心
chair n 椅子
challenge n 挑战
chance n 机会 机会;可能性
change v 改变
choose v 挑选
circuit n 电路 电路;巡回
city n 城市
class n 班级 班级;类别
clean adj 干净的
climate n 气候
close v 关闭
clothes n 衣服
collect v 收集
color n 颜色
common adj 常见的
compare v 比较
complete v 完成
concept n 概念
confident adj 自信的
confirm v 确认 确认;证实
connect v 连接 连接;联系
consider v 考虑
construct v 建造 建造;构建
context n 语境 语境;背景
continue v 继续
correct adj 正确的
courage n 勇气
course n 课程 课程;进程
create v 创造
crucial adj 关键的
culture n 文化
cut v 切割

daily adj 每日的
dance v 跳舞
danger n 危险
dark adj 黑暗的
daughter n 女儿
decade n 十年
decide v 决定
declare v 宣布 宣布;声明
deep adj 深的
defend v 保卫 保卫;辩护
define v 定义 定义;界定
degree n 程度 程度;学位
deliver v 递送 递送;发表
demand n 需求
depend v 依赖
describe v 描述
despite prep 尽管
develop v 发展 发展;开发
different adj 不同的
difficult adj 困难的
discover v 发现
discuss v 讨论
disease n 疾病
distance n 距离
down adv 向下
draw v 绘画 绘画;拉动
dream n 梦想 梦想;梦境
drink v 喝
drive v 驾驶
during prep 在其间 在…期间
duty n 职责

early adv 提早
earn v 赚取
earth n 地球 地球;土壤
easily adv 容易地
east n 东方
education n 教育
effect n 效果 效果;影响
effort n 努力
either adv 也不 用于否定句末
electric adj 电动的 与电有关的
empty adj 空的
encourage v 鼓励
energy n 能量 能量;活力
enjoy v 享受
enough adj 足够的
enter v 进入 输入;进入
entire adj 整个的
equal adj 相等的
escape v 逃脱
even adv 甚至
exact adj 确切的
example n 例子
except prep 除外
excited adj 兴奋的
exercise n 锻炼 锻炼;练习
expect v 期待 期待;预料
explain v 解释
express v 表达
extra adj 额外的

face n 脸 脸;表面
fact n 事实
fail v 失败 失败;不及格
fair adj 公平的
fall v 落下
family n 家庭
famous adj 著名的
fast adv 快速地
father n 父亲
feel v 感觉
field n 田野 田野;领域
fight v 打斗
fill v 填满
finally adv 终于
find v 找到
finger n 手指
fire n 火 火;火灾
first adv 首先
floor n 地板 地板;楼层
flower n 花朵
follow v 跟随
food n 食物
forget v 忘记
free adj 自由的 自由的;免费的
friend n 朋友
from prep 来自
full adj 满的
future n 未来

game n 游戏 比赛;游戏
garden n 花园
gas n 气体 气体;汽油
general adj 总体的
get v 得到
gift n 礼物 礼物;天赋
girl n 女孩
give v 给予
glad adj 高兴的
glass n 玻璃 玻璃;玻璃杯
goal n 目标 目标;进球
gold n 黄金
good adj 好的
government n 政府
grade n 成绩 成绩;年级
grass n 草
great adj 极好的 极好的;伟大的
green adj 绿色的
ground n 地面
group n 群体
grow v 生长 生长;种植
guess v 猜测
guide n 向导 向导;指南

habit n 习惯
hair n 头发
hand n 手
happen v 发生
happy adj 快乐的
hard adv 用力地 用力地;努力地
hate v 憎恨
head n 头部 头部;负责人
health n 健康
hear v 听见
heart n 心脏
heavy adj 重的
help v 帮助
here adv 在这里
hide v 隐藏
high adj 高的
history n 历史
hold v 握住 握住;举行
home n 家
hope v 希望
hot adj 热的
house n 房屋
human adj 人类的
hungry adj 饥饿的

ice n 冰
idea n 想法
identify v 识别
ignore v 忽视
ill adj 生病的
image n 图像 图像;形象
imagine v 想象
immediately adv 立即
important adj 重要的
improve v 改善
include v 包含
increase v 增加
indeed adv 的确
independent adj 独立的
inform v 告知
information n 信息
inside prep 在里面
instead adv 转而
interest n 兴趣 兴趣;利息
into prep 到里面
introduce v 介绍
invent v 发明
invite v 邀请
island n 岛屿
item n 项目

jacket n 夹克
jam n 果酱 果酱;堵塞
jeans n 牛仔裤
job n 工作
join v 加入
joke n 玩笑
journey n 旅程
joy n 喜悦
judge v 判断
juice n 果汁
jump v 跳跃
just adv 仅仅 仅仅;刚刚

keep v 保持
key n 钥匙 钥匙;关键
keyboard n 键盘
kick v 踢
kid n 小孩
kill v 杀死
kind adj 友善的
king n 国王
kitchen n 厨房
knee n 膝盖
knife n 刀具
knock v 敲击
know v 知道

label n 标签
lake n 湖泊
land n 陆地 陆地;土地
language n 语言
large adj 大的
late adv 较晚 较晚;逾时
later adv 后来
laugh v 笑
lead v 引领
learn v 学习
leave v 离开
left adj 左边的
lend v 借出
less adv 较少地
lesson n 一节课 一节课;教训
letter n 字母 字母;信件
level n 水平 水平;级别
library n 图书馆
life n 生命 生命;生活
light n 光线
like v 喜欢
line n 线条 线条;队列
listen v 听
local adj 当地的
long adj 长的
look v 看
lose v 失去 失去;输掉
low adj 低的
lucky adj 幸运的

machine n 机器
main adj 主要的
make v 制作 制作;使得
manage v 管理
many adj 许多的
map n 地图
market n 市场
match n 比赛 比赛;火柴
matter n 事情 事情;物质
maybe adv 也许
meal n 一餐
mean v 意味着
meet v 遇见
member n 成员
memory n 记忆
message n 消息
method n 方法
mind n 头脑
minute n 分钟
miss v 想念 想念;错过
moment n 片刻
money n 钱
month n 月份
morning n 早晨
most adv 最
mother n 母亲
move v 移动
music n 音乐

name n 名字
nation n 国家
natural adj 自然的
near prep 靠近
nearly adv 差不多
necessary adj 必要的
neck n 脖子
need v 需要
never adv 从不
new adj 新的
news n 新闻
next adj 下一个的
nice adj 令人愉快的
night n 夜晚
noise n 噪声
north n 北方
notice v 注意到
number n 数字 数字;号码

object n 物体
obtain v 获得
obvious adj 明显的
ocean n 海洋
offer v 提供
office n 办公室
often adv 经常
once adv 曾经 曾经;一次
only adv 唯独
open v 打开
opinion n 意见
opposite adj 相反的
order n 顺序 顺序;订单
original adj 原始的 原始的;原创的
other adj 其他的
outside prep 在外面
over prep 在上空 在…上方
own v 拥有

page n 页
paint v 涂色 涂色;绘画
pair n 一对
paper n 纸张 纸张;论文
parent n 家长
part n 部分 部分;零件
party n 聚会 聚会;政党
pass v 通过
pay v 付款
peace n 和平
people n 人们
perhaps adv 或许
person n 个人
pick v 拾取 拾取;采摘
picture n 图片
place n 地方
plan n 计划
plant n 植物 植物;工厂
play v 玩耍 玩耍;演奏
point n 点 点;要点
popular adj 受欢迎的
possible adj 可能的
power n 力量 力量;权力
practice v 练习
prepare v 准备
price n 价格
problem n 问题
produce v 生产
protect v 保护
public adj 公共的
push v 推
put v 放置

quality n 质量
quarter n 四分之一 四分之一;季度
queen n 女王
question n 疑问 疑问;题目
queue n 队列
quick adj 迅速的
quiet adj 安静的
quit v 退出
quite adv 相当
quiz n 小测验
quote v 引用

race n 赛跑 赛跑;竞赛
rain n 雨
raise v 举起 举起;抚养
reach v 抵达 够到;抵达
read v 阅读
ready adj 准备好的
real adj 真实的
reason n 理由
receive v 收到
record n 记录 记录;唱片
reduce v 减少
refuse v 拒绝
remember v 记得
repeat v 重复
reply v 回复
report n 报告
require v 要求
rest v 休息
result n 结果
return v 返回 返回;归还
rich adj 富有的
right adj 右边的
rise v 上升
road n 道路
room n 房间 房间;空间
rule n 规则
run v 跑步

safe adj 安全的
same adj 相同的
save v 保存 保存;挽救
school n 学校
science n 科学
sea n 海
search v 搜寻
see v 看见
seem v 似乎
sell v 出售
send v 发送
service n 服务
set v 设置 设置;摆放
share v 分享
short adj 短的
show v 展示
since prep 自从
sing v 唱歌
sleep v 睡觉
slowly adv 缓慢地
small adj 小型的
sometimes adv 有时
soon adv 很快
sound n 声音
speak v 说话
special adj 特别的
spend v 花费
stand v 站立
start n 开端
stay v 停留
still adv 仍然
story n 故事
strong adj 强壮的
study v 研习
summer n 夏天
sure adj 有把握的
sweet adj 甜的

table n 桌子 桌子;表格
take v 拿取
talk v 谈话
tall adj 个子高的
teach v 教授
team n 团队
tell v 告诉
test n 测验
than prep 比 比;用于比较
thank v 感谢
then adv 然后
there adv 在那里
thing n 东西
think v 思考
through prep 穿过
throughout prep 遍及 遍及;贯穿
time n 时间
tired adj 疲倦的
today adv 今天
together adv 一起
tomorrow adv 明天
too adv 太 太;也
toward prep 朝向
town n 城镇
train n 火车
travel v 旅行
tree n 树
true adj 真的
try v 试一试
turn v 转动

ugly adj 难看的
uncle n 叔叔 叔叔;舅舅
under prep 在底下
understand v 理解
unfair adj 不公平的
uniform n 制服
unique adj 独特的
unit n 单位
until prep 直到
upon prep 在上面 在…之上
upstairs adv 在楼上 往楼上;在楼上
urban adj 城市的
use v 使用
useful adj 有用的
usual adj 通常的
usually adv 通常

valuable adj 有价值的
value n 价值
variety n 多样性 多样性;种类
vegetable n 蔬菜
very adv 非常
via prep 经由
video n 视频
view n 视野 视野;观点
village n 村庄
visit v 拜访 拜访;参观
voice n 嗓音
volume n 体积 体积;音量
vote v 投票

wait v 等待
walk v 步行
want v 想要
warm adj 温暖的
wash v 清洗
watch v 观看
water n 水
wear v 穿戴
week n 星期
well adv 好好地
wheel n 车轮
white adj 白色的
wide adj 宽的
win v 获胜
window n 窗户
winter n 冬天
with prep 和 和;用;带有
within prep 在范围内 在…范围内
without prep 没有
word n 单词
work v 工作
world n 世界
write v 写
wrong adj 错误的

xenon n 氙
xylophone n 木琴

yard n 院子 院子;长度单位
year n 年
yellow adj 黄色的
yesterday adv 昨天
yet adv 至今 至今;还
young adj 年轻的
youth n 青年 青年;青春

zebra n 斑马
zero n 零
zone n 区域
zoo n 动物园
"""

VOCAB = [
    (en, pos, short, full[0] if full else short)
    for row in VOCAB_ROWS.splitlines()
    if row
    for en, pos, short, *full in [row.split()]
]
# Include the v2.0 screens while their firmware is under development.
# Source scanning picks up exact literals and later changes after integration.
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
    "每日远征", "开始远征", "远征结算", "远征完成", "学习日",
    "到期复习", "新词预习", "待考", "遭遇词怪", "词怪血量", "词怪图鉴",
    "英选中", "中选英", "英译中", "中译英", "拼写", "补全单词", "选字母",
    "方向键直选", "不会", "正确答案", "答题数", "正确率", "复习词", "新词",
    "记忆盒", "待复习", "已驯服", "领取宝箱", "宝箱奖励", "获得鱼干",
    "设置菜单", "休息一下", "按任意键唤醒",
    "喵", "呀", "啦", "哦", "吧", "呢", "的", "了", "中", "英", "词",
    "、", "，", "。", "！", "？", "：", "；", "（", "）", "—", "～",
]

# Letter confusions cover sound, shape, and common spelling substitutions.
CONFUSABLE = dict(zip(string.ascii_lowercase, (
    "eoi", "pvd", "skz", "tbp", "aio", "vpw", "jkc", "nkr", "eay",
    "gdy", "cqg", "irt", "nrl", "mrl", "uae", "btd", "kgc", "lwn",
    "czt", "dps", "ovw", "fbw", "vmu", "zks", "iej", "sxc",
)))
VOWEL_PAIRS = {"ai", "ea", "ee", "ei", "ie", "oa", "oo", "ou"}
SILENT_INITIALS = {"gn", "kn", "ps", "wr"}
SILENT_LETTERS = {"island": 1, "listen": 3, "talk": 2, "walk": 2}

# Distinguish near-equivalent glosses whose wording alone would make the
# English-to-Chinese answer ambiguous, including alternate flashcard senses.
NEAR_SYNONYMS = (
    "above over upon",
    "below beneath under",
    "across through",
    "arrive reach",
    "beautiful nice",
    "catch hold",
    "choose pick",
    "course lesson",
    "decide choose",
    "describe explain",
    "draw paint",
    "get obtain receive",
    "glad happy",
    "good great",
    "hear listen",
    "house home",
    "idea opinion",
    "increase raise rise",
    "inside into",
    "learn study practice",
    "look see watch",
    "make create produce",
    "maybe perhaps",
    "message information",
    "nearly almost",
    "often usually",
    "only just",
    "pay spend",
    "person people",
    "protect save",
    "question problem",
    "quiet calm",
    "real true correct right",
    "reason cause",
    "speak talk tell",
    "sound voice",
    "use apply",
)


def pick_distractors(index, candidates, glosses, synonym_groups, rng):
    en = VOCAB[index][0]
    used_glosses = set(glosses[index])
    blocked_words = set(synonym_groups[en])
    ranked = []
    for other in candidates:
        other_en = VOCAB[other][0]
        if other == index or other_en in blocked_words or used_glosses & glosses[other]:
            continue
        length_gap = abs(len(en) - len(other_en))
        prefix_length = 0
        for actual, candidate in zip(en, other_en):
            if actual != candidate:
                break
            prefix_length += 1
        ranked.append(((length_gap > 2, -prefix_length, length_gap, rng.random()), other))

    chosen = []
    for _, other in sorted(ranked):
        other_en = VOCAB[other][0]
        if other_en in blocked_words or used_glosses & glosses[other]:
            continue
        chosen.append(other)
        used_glosses.update(glosses[other])
        blocked_words.update(synonym_groups[other_en])
        if len(chosen) == 3:
            return chosen
    raise ValueError(f"Fewer than three distinct same-POS distractors for {en!r}")


def make_spelling_puzzle(en, known_words, rng):
    ranked = []
    for i in range(1, len(en)):
        letter = en[i]
        wrong = CONFUSABLE[letter]
        # Avoid giving the learner another word from the deck as an answer.
        if any(en[:i] + choice + en[i + 1:] in known_words for choice in wrong):
            continue
        neighbors = (en[i - 1:i + 1], en[i:i + 2])
        if letter * 2 in neighbors or VOWEL_PAIRS.intersection(neighbors):
            priority = 3
        elif (
            (letter == "e" and i == len(en) - 1)
            or (i == 1 and en[:2] in SILENT_INITIALS)
            or i == SILENT_LETTERS.get(en)
            or "gh" in neighbors
        ):
            priority = 2
        elif letter in "aeioucgksj":
            priority = 1
        else:
            priority = 0
        ranked.append((priority, i < len(en) - 1, rng.random(), i))

    if not ranked:
        raise ValueError(f"No spelling blank for {en!r} without another deck word")
    _, _, _, blank = max(ranked)
    wrong = list(CONFUSABLE[en[blank]])
    rng.shuffle(wrong)
    return blank, wrong


def make_vocab_header():
    rng = random.Random(SEED)
    buckets = defaultdict(list)
    for i, (_, pos, _, _) in enumerate(VOCAB):
        buckets[pos].append(i)
    glosses = [{short, *full.split(";")} for _, _, short, full in VOCAB]
    known_words = {en for en, _, _, _ in VOCAB}
    synonym_groups = defaultdict(set)
    for group in NEAR_SYNONYMS:
        words = set(group.split())
        for en in words:
            synonym_groups[en].update(words - {en})

    lines = [
        "// Generated by tools/gen_assets.py",
        "#pragma once",
        "#include <stdint.h>",
        "",
        "enum PosId : uint8_t {",
        "  POS_NOUN  = 0, // n.",
        "  POS_VERB  = 1, // v.",
        "  POS_ADJ   = 2, // adj.",
        "  POS_ADV   = 3, // adv.",
        "  POS_OTHER = 4  // prep. / conj.",
        "};",
        "",
        f"static constexpr uint16_t VOCAB_COUNT = {len(VOCAB)};",
        "",
        "struct VocabWord {",
        "  const char* en;",
        "  uint8_t     posId;",
        "  const char* pos;",
        "  const char* cnShort;",
        "  const char* cnFull;",
        "  uint16_t    distractors[3];",
        "  uint8_t     blankPos;",
        "  char        blankWrong[3];",
        "};",
        "",
        "static const VocabWord VOCAB_LIST[VOCAB_COUNT] = {",
    ]
    for i, (en, pos, short, full) in enumerate(VOCAB):
        distractors = pick_distractors(i, buckets[pos], glosses, synonym_groups, rng)
        choices = ", ".join(map(str, distractors))
        blank, wrong = make_spelling_puzzle(en, known_words, rng)
        wrong_letters = ", ".join(f"'{letter}'" for letter in wrong)
        lines.append(
            f'  {{"{en}", {POS_NAMES[POS_IDS[pos]]}, "{pos}.", "{short}", "{full}", '
            f"{{{choices}}}, {blank}, {{{wrong_letters}}}}},"
        )
    return "\n".join([*lines, "};", ""])


def collect_glyphs(vocab_header):
    texts = [*UI_STRINGS, vocab_header]
    for _, _, short, full in VOCAB:
        texts.extend((short, full))
    for source in OUT_DIR.iterdir():
        if source.suffix in (".ino", ".h") and source.name not in ("cn_font12.h", "vocab_data.h"):
            texts.append(source.read_text(encoding="utf-8-sig"))
    # Scan the new vocab header supplied above so stale on-disk words cannot affect a build.
    return sorted({ch for text in texts for ch in text if ord(ch) > 127})


def render_glyph_12x12(ch, font):
    # Leave room on every side to detect ink outside the extraction rectangle.
    # SimSun's 12 px bitmap strike has a blank top row; retain rows y=1..12.
    origin = 12
    y_off = 1
    img = Image.new("1", (40, 40), 0)
    ImageDraw.Draw(img).text((origin, origin), ch, font=font, fill=1)
    bbox = img.getbbox()
    left, top = origin, origin + y_off
    assert bbox and left <= bbox[0] < bbox[2] <= left + 12 and (
        top <= bbox[1] < bbox[3] <= top + 12
    ), f"Glyph {ch!r} (U+{ord(ch):04X}) outside 12x12: bbox={bbox}"

    rows = []
    for y in range(top, top + 12):
        bits = 0
        for x in range(left, left + 12):
            bits = (bits << 1) | img.getpixel((x, y))
        rows.append(bits)
    return rows


def make_font_header(chars):
    font = ImageFont.truetype(str(FONT_PATH), 12)
    lines = [
        "// Generated by tools/gen_assets.py",
        "#pragma once",
        "#include <stdint.h>",
        "#include <pgmspace.h>",
        "",
        f"static constexpr uint16_t CN_FONT_COUNT = {len(chars)};",
        "",
        "struct CnGlyph12 {",
        "  uint16_t codepoint;",
        "  uint16_t rows[12]; // Only the lower 12 bits are used (bit 11 = left).",
        "};",
        "",
        "static const CnGlyph12 CN_FONT_12[CN_FONT_COUNT] PROGMEM = {",
    ]
    for ch in chars:
        assert ord(ch) <= 0xFFFF, f"Glyph {ch!r} does not fit the 16-bit font index"
        hex_rows = ", ".join(f"0x{row:03X}" for row in render_glyph_12x12(ch, font))
        lines.append(f"  {{0x{ord(ch):04X}, {{{hex_rows}}}}}, // {ch}")
    return "\n".join([*lines, "};", ""])


def main():
    vocab_header = make_vocab_header()
    chars = collect_glyphs(vocab_header)
    font_header = make_font_header(chars)
    (OUT_DIR / "vocab_data.h").write_text(vocab_header, encoding="utf-8", newline="\n")
    (OUT_DIR / "cn_font12.h").write_text(font_header, encoding="utf-8", newline="\n")
    print(f"Generated {len(VOCAB)} words and {len(chars)} SimSun glyphs (12x12, zero clipping).")


if __name__ == "__main__":
    main()
