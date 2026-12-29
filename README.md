# 小易 · 便利店顾客自助查价机

一台摆在便利店里的自助查价机：顾客喊一声商品名，或者输入条码后 6 位，屏幕就显示价格，不用再拿着商品去收银台问店员。

基于开源项目 [小智 ESP32（78/xiaozhi-esp32）](https://github.com/78/xiaozhi-esp32) 二次开发，语音对话走小智的云端服务，查价在本地完成（价目表编译进固件，断网也能输条码查价）。

## 演示视频

全功能实测（语音查价、同音纠错、输条码、管理员加新品、全功能对话）：

https://github.com/user-attachments/assets/85b2e2fd-a4e5-48d9-909f-120c1944c674

高清版下载：[docs/demo.mp4](docs/demo.mp4)

## 截图

| 首页待机 | 语音查价结果 |
|---|---|
| ![首页待机](docs/screenshots/home.jpg) | ![语音查价结果](docs/screenshots/price-result.jpg) |
| 喊一声「你好小易」，或输入商品条码后6位 | 说出商品名，价格大字显示 |

| 多商品匹配列表 | 输条码后6位 |
|---|---|
| ![多商品匹配列表](docs/screenshots/match-list.jpg) | ![输条码后6位](docs/screenshots/barcode-input.jpg) |
| 匹配到多件时列表点选，同音误识也能纠错 | 输入条码最后六个数字，输满自动查询 |

## 硬件

- 微雪 ESP32-S3-Touch-LCD-7C-BOX（7 英寸 800×480 触摸屏，自带麦克风和双喇叭，USB 供电）
- 只支持 2.4GHz WiFi（ESP32-S3 的限制）

不支持扫码。早期试过外接扫码模块，这块主机的扩展口接不进去，最终放弃，查价只走语音和输条码后 6 位。

## 功能

- **语音问价**：唤醒词「你好小易」，说商品名查价；同音/近音误识本地模糊纠错（例如把「东方树叶」听成「东方树业」也能找到）
- **输条码后 6 位**查价，多件匹配时列表点选
- **管理员模式**：长按首页头像输 4 位密码，可加新品、改价、删本地记录（断电不丢）；语音口令可进出全功能对话（聊天、天气、听歌等，走小智云端）
- 顾客只能查价，输错只提示没查询到，不会弹出添加入口

## 换成你自己的价目

价目表在 `main/boards/common/price_db.tsv`，仓库里是 12 条示例数据。格式每行三列，制表符分隔：

```
条码	商品名	价格（分）
6900000000011	示例矿泉水550ML	200
```

从收银系统导出商品表，整理成这个格式覆盖该文件，重新编译即可。注意：真实价目不要提交到公开仓库。

## 设置管理员密码和语音口令

复制示例配置并填入自己的值：

```bash
cp main/boards/common/xiaoyi_site_config.example.h main/boards/common/xiaoyi_site_config.h
```

在 `xiaoyi_site_config.h` 里设置 4 位管理员 PIN 和进出全功能的语音口令。这个文件已写入 `.gitignore`，不要提交；用真值编译出的固件也不要公开分发。

不设置也可以编译（管理员和语音口令功能关闭），只保留顾客查价。

## 编译与刷机

需要 ESP-IDF（本项目在 v6.1 下开发）和小智的板型配置，板型选 `waveshare/esp32-s3-touch-lcd-7c`。上游的编译说明见 [README_upstream_zh.md](README_upstream_zh.md)。

日常更新只刷 app 分区（0x200000），保留设备上的 WiFi 配置和本地添加的商品：

```bash
esptool.py --chip esp32s3 -p <串口> write_flash 0x200000 build/xiaozhi.bin
```

整片刷写（0x0）会清掉 WiFi 和本地商品，只在首次刷机或救砖时用。

## 致谢与许可

- 上游：[78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)，MIT 许可，见 [LICENSE](LICENSE)
- 注意：小智开源版的云端服务条款对商用有限制。自己店里测试没问题；如果要把整机卖给别人或大规模商用，先确认小智官方的商用授权，或自建语音服务器。
- 首页的店员形象图为作者自有角色图。
