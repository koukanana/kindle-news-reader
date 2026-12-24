#!/bin/sh
# Name: 新闻
# Author: koukanana
# Icon: /mnt/us/newsreader/icon.png
# DontUseFBInk
# 记录每次被书库点开的时刻：排查“点第一下没反应”时，有这条说明点按已到达脚本（问题在脚本/程序内），
# 没有则是系统/启动器（SH_Integration）层把这次点按吃掉了
echo "---- $(date) 书库入口触发（pid $$）----" >> /mnt/us/newsreader/data/run.log 2>/dev/null
exec sh /mnt/us/newsreader/start.sh
