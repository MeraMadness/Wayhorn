#!/usr/bin/env python3
"""Build wayhorn-messenger.tdesktop-theme: Telegram Desktop in the colours of Windows Live Messenger 2009 on Vista
(the palette of shell/vesktop/wayhorn-messenger.theme.css) with a drawn sky background.

   shell/telegram/make-theme.py [folder]      (default: build/) writes wayhorn-messenger.tdesktop-theme and
                                              wayhorn-messenger-dark.tdesktop-theme (Media Center's black)

A .tdesktop-theme is a zip with colors.tdesktop-theme (key: #rrggbb[aa]; or key: otherKey;) and background.jpg.
Keys left out keep Telegram's defaults; keys an older Telegram does not know are ignored."""
import io, math, os, random, sys, zipfile
from PIL import Image, ImageDraw, ImageFilter

# ---------- Messenger 2009 ----------
SKY_TOP, SKY_BOTTOM = "#c9e1f7", "#eef6fd"
PANE, PANE_ALT = "#ffffff", "#f4f9fe"
LINE, LINE_STRONG = "#b6cde6", "#7da2ce"
NAVY, TEXT, MUTED, LINK = "#1e395b", "#1e1e1e", "#5b6b80", "#0066cc"
HOT, SEL, SEL_DEEP = "#e8f3fd", "#dcebfc", "#c1dbfc"
BLUE, BLUE_HOT, BLUE_DOWN = "#2f7fd6", "#3d92e8", "#2269b8"      # Messenger's glass buttons, flattened
ONLINE, AWAY, BUSY = "#3cb43c", "#f5a100", "#e0352b"
OUT_BG, OUT_SEL = "#e3effc", "#c7dcf6"                           # your messages: pale Messenger blue
IN_SEL = "#d6e7fa"

colors = {
	# window, text, accents
	"windowBg": PANE, "windowFg": TEXT, "windowBgOver": HOT, "windowBgRipple": SEL_DEEP,
	"windowSubTextFg": MUTED, "windowSubTextFgOver": "#4e5e73", "windowBoldFg": NAVY, "windowBoldFgOver": NAVY,
	"windowBgActive": BLUE, "windowFgActive": "#ffffff", "windowActiveTextFg": LINK,
	"windowShadowFg": "#1e395b", "windowShadowFgFallback": HOT, "shadowFg": "#1e395b1c",
	"activeButtonBg": BLUE, "activeButtonBgOver": BLUE_HOT, "activeButtonBgRipple": BLUE_DOWN,
	"activeButtonSecondaryFg": "#d9ebff", "activeLineFg": "#3399ff", "activeLineFgError": BUSY,
	"lightButtonBg": PANE, "lightButtonBgOver": HOT, "lightButtonBgRipple": SEL_DEEP, "lightButtonFg": LINK,
	"attentionButtonFg": BUSY, "attentionButtonFgOver": "#c42b22", "attentionButtonBgOver": "#fde4e2", "attentionButtonBgRipple": "#f8cbc7",
	"menuBg": "#f7fafd", "menuBgOver": SEL, "menuBgRipple": SEL_DEEP, "menuIconFg": "#4a6a92", "menuIconFgOver": NAVY,
	"menuSubmenuArrowFg": NAVY, "menuFgDisabled": "#a7b4c4", "menuSeparatorFg": "#d5e2f0",
	"scrollBarBg": "#7da2ce99", "scrollBarBgOver": "#5b86bccc", "scrollBg": "#b6cde633", "scrollBgOver": "#b6cde666",
	"smallCloseIconFg": "#9aaabd", "smallCloseIconFgOver": NAVY,
	"placeholderFg": "#8b9bb0", "placeholderFgActive": "#a9b8ca", "inputBorderFg": LINE,
	"filterInputBorderFg": "#3399ff", "filterInputActiveBg": PANE, "filterInputInactiveBg": "#e6f0fb",
	"checkboxFg": LINE_STRONG, "sliderBgInactive": "#d5e2f0", "sliderBgActive": BLUE,
	"tooltipBg": "#fdfeff", "tooltipFg": "#3b5272", "tooltipBorderFg": "#7da2ce",
	# Telegram's own title bar (with "Use system window frame" off): the sky, Vista's red close button
	"titleBg": SKY_TOP, "titleBgActive": SKY_TOP, "titleButtonBg": SKY_TOP, "titleButtonFg": "#4a6a92",
	"titleButtonBgOver": "#dcebfc", "titleButtonFgOver": NAVY, "titleButtonCloseBgOver": "#c7413b",
	"titleFg": "#5b6b80", "titleFgActive": NAVY, "titleShadow": "#1e395b10",
	"layerBg": "#0f223870",
	# boxes
	"boxBg": PANE, "boxTextFg": TEXT, "boxTextFgGood": ONLINE, "boxTextFgError": BUSY, "boxTitleFg": NAVY,
	"boxTitleAdditionalFg": MUTED, "boxDividerBg": PANE_ALT, "boxDividerFg": LINE,
	"contactsBgOver": HOT, "contactsNameFg": NAVY, "contactsStatusFgOnline": ONLINE,
	"secretChatFg": ONLINE, "callArrowFg": ONLINE, "callArrowMissedFg": BUSY,
	# intro (login) cover: the sky
	"introBg": PANE, "introTitleFg": NAVY, "introCoverTopBg": "#3b8ad9", "introCoverBottomBg": "#8cc3f0",
	"introCoverIconsFg": "#bfe0ff", "introCoverPlaneTrace": "#ffffff69",
	# chat list: white with Explorer's selection (pale blue, navy text) instead of a solid bar
	"dialogsBg": PANE, "dialogsNameFg": NAVY, "dialogsDateFg": MUTED, "dialogsTextFg": MUTED, "dialogsTextFgService": LINK,
	"dialogsDraftFg": BUSY, "dialogsSentIconFg": ONLINE, "dialogsSendingIconFg": "#a7b4c4",
	"dialogsUnreadBg": BLUE, "dialogsUnreadBgMuted": "#a7b4c4", "dialogsOnlineBadgeFg": ONLINE,
	"dialogsVerifiedIconBg": BLUE, "dialogsArchiveFg": "#3b5272",
	"dialogsBgOver": HOT, "dialogsSentIconFgOver": ONLINE,
	"dialogsBgActive": SEL_DEEP, "dialogsNameFgActive": NAVY, "dialogsDateFgActive": "#3b5272", "dialogsTextFgActive": "#2c4566",
	"dialogsTextFgServiceActive": LINK, "dialogsDraftFgActive": BUSY, "dialogsVerifiedIconBgActive": BLUE,
	"dialogsVerifiedIconFgActive": "#ffffff", "dialogsSendingIconFgActive": "#5b6b80", "dialogsSentIconFgActive": ONLINE,
	"dialogsUnreadBgActive": BLUE, "dialogsUnreadBgMutedActive": "#7d8fa6", "dialogsUnreadFgActive": "#ffffff",
	"dialogsOnlineBadgeFgActive": PANE, "dialogsRippleBg": SEL, "dialogsRippleBgActive": "#a9cbf5",
	"dialogsChatIconFgActive": NAVY, "dialogsScamFgActive": BUSY,
	"searchedBarBg": PANE_ALT, "searchedBarFg": MUTED,
	"topBarBg": "#d7e8f9", "historyPinnedBg": "#e8f2fc", "historyReplyBg": "#eef5fd",   # the sky strip over the chat, as Messenger's conversation header
	# emoji / stickers panel
	"emojiPanBg": PANE, "emojiPanCategories": PANE_ALT, "emojiPanHeaderFg": MUTED, "emojiPanHeaderBg": "#fffffff2", "emojiIconFg": "#7d93ad", "emojiSubIconFgActive": NAVY,
	# messages: theirs white, yours pale blue, both with a blue-grey edge
	"historyTextInFg": TEXT, "historyTextOutFg": TEXT, "historyLinkInFg": LINK, "historyLinkOutFg": LINK,
	"historyOutIconFg": BLUE, "historyOutIconFgSelected": BLUE_DOWN, "historySendingOutIconFg": "#8fb3dc", "historySendingInIconFg": "#a7b4c4",
	"historyCallArrowInFg": ONLINE, "historyCallArrowInFgSelected": ONLINE,
	"historyUnreadBarBg": PANE_ALT, "historyUnreadBarBorder": LINE, "historyUnreadBarFg": "#3b5272",
	"historyPeer1NameFg": "#c0392b", "historyPeer2NameFg": "#2e8b2e", "historyPeer3NameFg": "#b7790b", "historyPeer4NameFg": LINK,
	"historyPeer5NameFg": "#7a3fc4", "historyPeer6NameFg": "#c2386c", "historyPeer7NameFg": "#1f87a0", "historyPeer8NameFg": "#c25e16",
	"historyScrollBarBg": "#5b86bc80", "historyScrollBarBgOver": "#3f6ea8b0", "historyScrollBg": "#ffffff40", "historyScrollBgOver": "#ffffff66",
	"msgInBg": PANE, "msgInBgSelected": IN_SEL, "msgOutBg": OUT_BG, "msgOutBgSelected": OUT_SEL,
	"msgSelectOverlay": "#3399ff40", "msgStickerOverlay": "#3399ff70",
	"msgInServiceFg": LINK, "msgInServiceFgSelected": LINK, "msgOutServiceFg": BLUE_DOWN, "msgOutServiceFgSelected": BLUE_DOWN,
	"msgInShadow": "#7da2ce55", "msgInShadowSelected": "#5b86bc55", "msgOutShadow": "#7da2ce66", "msgOutShadowSelected": "#5b86bc66",
	"msgInDateFg": "#8b9bb0", "msgInDateFgSelected": "#5b7ea8", "msgOutDateFg": "#6f8db3", "msgOutDateFgSelected": "#4f75a6",
	"msgServiceFg": "#ffffff", "msgServiceBg": "#4f7fb8a0", "msgServiceBgSelected": "#3f6ea8c0",
	"msgInReplyBarColor": "#3399ff", "msgInReplyBarSelColor": "#3399ff", "msgOutReplyBarColor": BLUE, "msgOutReplyBarSelColor": BLUE_DOWN,
	"msgInMonoFg": "#2c5d8f", "msgOutMonoFg": "#2c5d8f",
	"msgFileThumbLinkOutFg": LINK, "msgFileThumbLinkOutFgSelected": LINK,
	"msgFileInBg": BLUE, "msgFileInBgOver": BLUE_HOT, "msgFileInBgSelected": BLUE_DOWN,
	"msgFileOutBg": BLUE, "msgFileOutBgSelected": BLUE_DOWN,
	"msgWaveformInActive": BLUE, "msgWaveformInActiveSelected": BLUE_DOWN, "msgWaveformInInactive": "#cddcec", "msgWaveformInInactiveSelected": "#a9c4e3",
	"msgWaveformOutActive": BLUE, "msgWaveformOutActiveSelected": BLUE_DOWN, "msgWaveformOutInactive": "#b9d2ef", "msgWaveformOutInactiveSelected": "#9dbde3",
	"mediaOutFg": "#6f8db3", "mediaOutFgSelected": "#4f75a6",
	"msgDateImgBg": "#1e395b70", "msgDateImgBgSelected": "#1e395b99",
	"toastBg": "#1e395be8",
	# compose area: Messenger's white input under a pale strip
	"historyComposeAreaBg": "#eef5fd", "historyComposeButtonBg": "#e3eefb", "historyComposeAreaFg": TEXT, "historyComposeAreaFgService": MUTED,
	"historyComposeIconFg": "#4a6a92", "historyComposeIconFgOver": NAVY, "historySendIconFg": BLUE, "historySendIconFgOver": BLUE_HOT,
	"historyReplyIconFg": BLUE, "historyComposeButtonBgOver": HOT, "historyComposeButtonBgRipple": SEL_DEEP,
	"historyToDownBg": PANE, "historyToDownBgOver": HOT, "historyToDownFg": "#4a6a92", "historyToDownFgOver": NAVY, "historyToDownShadow": "#1e395b40",
	"overviewCheckBgActive": BLUE, "profileStatusFgOver": "#4e6f96", "profileVerifiedCheckBg": BLUE,
	# side bar of folders: the navy of Messenger's contact-list header
	"sideBarBg": "#2c5282", "sideBarBgActive": "#1e395b", "sideBarBgRipple": "#24456f",
	"sideBarTextFg": "#c3d8ef", "sideBarTextFgActive": "#ffffff", "sideBarIconFg": "#c3d8ef", "sideBarIconFgActive": "#ffffff",
	"sideBarBadgeBg": "#3399ff", "sideBarBadgeBgMuted": "#7d93ad", "sideBarBadgeFg": "#ffffff",
	# main menu header and the rest
	"mainMenuBg": PANE, "mainMenuCoverBg": "#3b7fca", "mainMenuCloudBg": "#2c5282",
	"mediaPlayerBg": PANE_ALT, "mediaPlayerActiveFg": BLUE, "mediaPlayerInactiveFg": "#d5e2f0", "mediaPlayerDisabledFg": "#a9c4e3",
	"callBarBg": BLUE, "callBarMuteRipple": BLUE_DOWN,
	"notificationsBoxScreenBg": BLUE, "notificationSampleUserpicFg": BLUE,
	"trayCounterBg": BUSY, "outdateSoonBg": AWAY, "outdatedBg": BUSY,
	"rankAdminFg": ONLINE, "currencyFg": LINK, "dialogsMentionIconFg": BLUE, "dialogsReactionIconFg": BUSY,
}

# ---------- the dark one: Windows 7 Media Center's black (Wayhorn's dark mode), the selection in its blue ----------
D_PANE, D_PANE_ALT, D_LINE = "#121212", "#171819", "#343b42"
D_TEXT, D_BOLD, D_MUTED, D_LINK = "#d5d5d5", "#e6ebf1", "#98a2ae", "#8cbae8"
D_HOT, D_SEL, D_SEL_DEEP = "#1c2b3d", "#24578f", "#1b4677"
D_BLUE, D_BLUE_HOT, D_BLUE_DOWN = "#2f6db5", "#3a7fcc", "#24578f"
D_HEAD = "#1d2023"                                                  # the strips over and under the chat, the search box
dark = dict(colors)
dark.update({
	"windowBg": D_PANE, "windowFg": D_TEXT, "windowBgOver": D_HOT, "windowBgRipple": D_SEL_DEEP,
	"windowSubTextFg": D_MUTED, "windowSubTextFgOver": "#aab3be", "windowBoldFg": D_BOLD, "windowBoldFgOver": D_BOLD,
	"windowBgActive": D_BLUE, "windowActiveTextFg": D_LINK, "windowShadowFg": "#000000", "windowShadowFgFallback": D_PANE, "shadowFg": "#00000040",
	"activeButtonBg": D_BLUE, "activeButtonBgOver": D_BLUE_HOT, "activeButtonBgRipple": D_BLUE_DOWN, "activeButtonSecondaryFg": "#cfe2f7",
	"activeLineFg": "#4a90d9",
	"lightButtonBg": D_PANE, "lightButtonBgOver": D_HOT, "lightButtonBgRipple": D_SEL_DEEP, "lightButtonFg": D_LINK,
	"attentionButtonFg": "#ff6a5c", "attentionButtonFgOver": "#ff8075", "attentionButtonBgOver": "#3a1d1b", "attentionButtonBgRipple": "#52251f",
	"menuBg": "#1a1b1c", "menuBgOver": D_HOT, "menuBgRipple": D_SEL_DEEP, "menuIconFg": "#aebcce", "menuIconFgOver": D_BOLD,
	"menuSubmenuArrowFg": D_TEXT, "menuFgDisabled": "#5d646c", "menuSeparatorFg": "#2b2f33",
	"scrollBarBg": "#4a5562aa", "scrollBarBgOver": "#5d6b7bdd", "scrollBg": "#ffffff10", "scrollBgOver": "#ffffff1c",
	"smallCloseIconFg": "#7b8590", "smallCloseIconFgOver": D_BOLD,
	"placeholderFg": "#7b8590", "placeholderFgActive": "#5d646c", "inputBorderFg": "#4e4f52",
	"filterInputBorderFg": "#4a90d9", "filterInputActiveBg": D_PANE, "filterInputInactiveBg": D_HEAD,
	"checkboxFg": "#5d6b7b", "sliderBgInactive": "#2d3033", "sliderBgActive": D_BLUE,
	"tooltipBg": "#1d1f21", "tooltipFg": "#c7ced6", "tooltipBorderFg": "#485e77",
	"titleBg": "#202224", "titleBgActive": "#202224", "titleButtonBg": "#202224", "titleButtonFg": "#9aa6b5",
	"titleButtonBgOver": "#2d3135", "titleButtonFgOver": D_BOLD, "titleFg": "#7b8590", "titleFgActive": D_TEXT, "titleShadow": "#00000020",
	"layerBg": "#000000a0",
	"boxBg": "#161718", "boxTextFg": D_TEXT, "boxTitleFg": D_BOLD, "boxTitleAdditionalFg": D_MUTED, "boxDividerBg": "#0d0d0d", "boxDividerFg": "#000000",
	"contactsBg": "#161718", "contactsBgOver": D_HOT, "contactsNameFg": D_BOLD,
	"introBg": D_PANE, "introTitleFg": D_BOLD, "introCoverTopBg": "#1b3f68", "introCoverBottomBg": "#2f6db5", "introCoverIconsFg": "#4a7fbf",
	"dialogsBg": D_PANE, "dialogsNameFg": D_BOLD, "dialogsDateFg": D_MUTED, "dialogsTextFg": D_MUTED, "dialogsTextFgService": D_LINK,
	"dialogsDraftFg": "#ff6a5c", "dialogsSendingIconFg": "#5d646c", "dialogsUnreadBg": D_BLUE, "dialogsUnreadBgMuted": "#4a5159",
	"dialogsVerifiedIconBg": D_BLUE, "dialogsArchiveFg": "#aebcce", "dialogsBgOver": D_HOT,
	"dialogsBgActive": D_SEL, "dialogsNameFgActive": "#ffffff", "dialogsDateFgActive": "#d3e3f5", "dialogsTextFgActive": "#d3e3f5",
	"dialogsTextFgServiceActive": "#ffffff", "dialogsDraftFgActive": "#ffb3ab", "dialogsVerifiedIconBgActive": "#ffffff", "dialogsVerifiedIconFgActive": D_SEL,
	"dialogsSendingIconFgActive": "#ffffff99", "dialogsSentIconFgActive": "#ffffff", "dialogsUnreadBgActive": "#ffffff", "dialogsUnreadBgMutedActive": "#a9c1dc",
	"dialogsUnreadFgActive": D_SEL, "dialogsOnlineBadgeFgActive": "#ffffff", "dialogsRippleBg": D_SEL_DEEP, "dialogsRippleBgActive": "#1b4677",
	"dialogsChatIconFgActive": "#ffffff", "dialogsScamFgActive": "#ffb3ab",
	"searchedBarBg": D_HEAD, "searchedBarFg": D_MUTED,
	"topBarBg": "#1f2225", "historyPinnedBg": D_HEAD, "historyReplyBg": D_HEAD,
	"emojiPanBg": "#161718", "emojiPanCategories": "#1b1c1d", "emojiPanHeaderFg": D_MUTED, "emojiPanHeaderBg": "#161718f2", "emojiIconFg": "#7b8590", "emojiSubIconFgActive": D_BOLD,
	"historyTextInFg": D_TEXT, "historyTextOutFg": "#e8eef5", "historyLinkInFg": D_LINK, "historyLinkOutFg": "#a9cdf2",
	"historyOutIconFg": "#6fa8e6", "historyOutIconFgSelected": "#8cbae8", "historySendingOutIconFg": "#5d7fa6", "historySendingInIconFg": "#5d646c",
	"historyUnreadBarBg": "#1a1b1c", "historyUnreadBarBorder": "#000000", "historyUnreadBarFg": D_LINK,
	"historyPeer1NameFg": "#ff7a6b", "historyPeer2NameFg": "#7fd36a", "historyPeer3NameFg": "#f0b94a", "historyPeer4NameFg": D_LINK,
	"historyPeer5NameFg": "#b893f5", "historyPeer6NameFg": "#f27aa5", "historyPeer7NameFg": "#5cc4dd", "historyPeer8NameFg": "#f39b54",
	"historyScrollBarBg": "#5d6b7b99", "historyScrollBarBgOver": "#7a8a9ccc", "historyScrollBg": "#00000040", "historyScrollBgOver": "#00000060",
	"msgInBg": "#1e2023", "msgInBgSelected": "#1f3550", "msgOutBg": "#1c3a5e", "msgOutBgSelected": "#24578f",
	"msgSelectOverlay": "#4a90d940", "msgStickerOverlay": "#4a90d970",
	"msgInServiceFg": D_LINK, "msgInServiceFgSelected": D_LINK, "msgOutServiceFg": "#a9cdf2", "msgOutServiceFgSelected": "#a9cdf2",
	"msgInShadow": "#00000060", "msgInShadowSelected": "#00000060", "msgOutShadow": "#00000060", "msgOutShadowSelected": "#00000060",
	"msgInDateFg": "#7b8590", "msgInDateFgSelected": "#8cbae8", "msgOutDateFg": "#86a8cf", "msgOutDateFgSelected": "#a9cdf2",
	"msgServiceBg": "#1c3a5ec0", "msgServiceBgSelected": "#24578fd0",
	"msgInReplyBarColor": "#4a90d9", "msgInReplyBarSelColor": "#4a90d9", "msgOutReplyBarColor": "#8cbae8", "msgOutReplyBarSelColor": "#a9cdf2",
	"msgInMonoFg": "#9cc3ea", "msgOutMonoFg": "#b9d6f3", "msgFileThumbLinkOutFg": "#a9cdf2", "msgFileThumbLinkOutFgSelected": "#a9cdf2",
	"msgFileInBg": D_BLUE, "msgFileInBgOver": D_BLUE_HOT, "msgFileInBgSelected": D_BLUE_HOT, "msgFileOutBg": "#4a85c8", "msgFileOutBgSelected": "#5a95d8",
	"msgWaveformInActive": "#4a90d9", "msgWaveformInActiveSelected": "#6fa8e6", "msgWaveformInInactive": "#3a4048", "msgWaveformInInactiveSelected": "#3f5570",
	"msgWaveformOutActive": "#a9cdf2", "msgWaveformOutActiveSelected": "#c9e0f8", "msgWaveformOutInactive": "#2f5784", "msgWaveformOutInactiveSelected": "#3a6aa0",
	"mediaOutFg": "#86a8cf", "mediaOutFgSelected": "#a9cdf2", "msgDateImgBg": "#00000080", "msgDateImgBgSelected": "#1c3a5ec0",
	"toastBg": "#202224f0",
	"historyComposeAreaBg": D_HEAD, "historyComposeAreaFg": D_TEXT, "historyComposeAreaFgService": D_MUTED,
	"historyComposeIconFg": "#aebcce", "historyComposeIconFgOver": D_BOLD, "historySendIconFg": "#4a90d9", "historySendIconFgOver": "#6fa8e6",
	"historyReplyIconFg": "#4a90d9", "historyComposeButtonBg": "#1a1c1e", "historyComposeButtonBgOver": D_HOT, "historyComposeButtonBgRipple": D_SEL_DEEP,
	"historyToDownBg": "#1e2023", "historyToDownBgOver": D_HOT, "historyToDownFg": "#aebcce", "historyToDownFgOver": D_BOLD, "historyToDownShadow": "#00000080",
	"overviewCheckBgActive": D_BLUE, "profileStatusFgOver": "#8cbae8", "profileVerifiedCheckBg": D_BLUE,
	"sideBarBg": "#0c0c0c", "sideBarBgActive": "#1b4677", "sideBarBgRipple": "#24578f",
	"sideBarTextFg": "#98a2ae", "sideBarIconFg": "#98a2ae", "sideBarBadgeBg": D_BLUE, "sideBarBadgeBgMuted": "#4a5159",
	"mainMenuBg": "#161718", "mainMenuCoverBg": "#1b3f68", "mainMenuCloudBg": "#24578f",
	"mediaPlayerBg": D_HEAD, "mediaPlayerActiveFg": "#4a90d9", "mediaPlayerInactiveFg": "#2d3033", "mediaPlayerDisabledFg": "#3f5570",
	"callBarBg": D_SEL, "callBarMuteRipple": D_SEL_DEEP, "notificationsBoxScreenBg": D_SEL, "notificationSampleUserpicFg": D_BLUE,
	"currencyFg": D_LINK, "dialogsMentionIconFg": D_BLUE, "dialogsReactionIconFg": "#ff6a5c", "boxTextFgError": "#ff6a5c",
	"notificationBg": "#161718", "stickerPreviewBg": "#121212b0", "statisticsChartInactive": "#2d303399", "statisticsChartActive": "#48525dd8",
})

def sky(w=2560, h=1600, seed=2009, dark=False):
	"""Messenger 2009's sky: a pale blue fall, soft light bubbles and one sweep of glass light."""
	def hexrgb(c): return tuple(int(c[i:i + 2], 16) for i in (1, 3, 5))
	top, bot = (hexrgb("#272c30"), hexrgb("#0e0f10")) if dark else (hexrgb("#8fc0ee"), hexrgb("#e4f0fc"))
	tint = (120, 170, 230) if dark else (255, 255, 255)                 # in the dark, Media Center's blue light
	img = Image.new("RGB", (w, h))
	px = img.load()
	for y in range(h):
		t = y / (h - 1)
		row = tuple(round(top[i] + (bot[i] - top[i]) * (t ** 0.8)) for i in range(3))
		for x in range(w):
			px[x, y] = row
	glow = Image.new("RGBA", (w, h), tint + (0,))      # white, so the blur does not grey the edges
	d = ImageDraw.Draw(glow)
	# a wide sweep of light across the upper part, as on the Messenger window's sky
	for k in range(40):
		a = 3 + k * 0.15
		y0 = h * 0.18 + k * 6
		d.arc((-w * 0.3, y0, w * 1.3, y0 + h * 1.1), 190, 350, fill=tint + (int(a),), width=14)
	rnd = random.Random(seed)
	for _ in range(45):
		r = rnd.uniform(18, 120)
		x, y = rnd.uniform(0, w), rnd.uniform(0, h * 0.9)
		alpha = int(rnd.uniform(24, 70) * (1 - y / h * 0.6) * (0.45 if dark else 1))
		d.ellipse((x - r, y - r, x + r, y + r), fill=tint + (alpha,))
		d.ellipse((x - r, y - r, x + r, y + r), outline=tint + (min(255, alpha * 2),), width=2)
	glow = glow.filter(ImageFilter.GaussianBlur(3))
	img = Image.alpha_composite(img.convert("RGBA"), glow).convert("RGB")
	return img

def write(out, pal, title, dark):
	text = "// %s. Made for Wayhorn.\n" % title
	text += "".join("%s: %s;\n" % (k, v) for k, v in pal.items())
	buf = io.BytesIO()
	sky(dark=dark).save(buf, "JPEG", quality=92)
	os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
	with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
		z.writestr("colors.tdesktop-theme", text)
		z.writestr("background.jpg", buf.getvalue())
	print(os.path.normpath(out))

def main():
	d = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build")
	write(os.path.join(d, "wayhorn-messenger.tdesktop-theme"), colors, "Wayhorn Messenger: Telegram Desktop in the colours of Windows Live Messenger 2009 on Vista", False)
	write(os.path.join(d, "wayhorn-messenger-dark.tdesktop-theme"), dark, "Wayhorn Messenger Dark: the same in Windows 7 Media Center's black", True)

if __name__ == "__main__":
	main()
