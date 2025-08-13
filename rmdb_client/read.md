在gener_data里先调用run.sh去生成测试数据
然后到rmdb_client/build里去调用./runload.sh去将所有的表都插入到服务器当中

（如果表中的数据没有生成则执行以上内容)


最后调用./runtest.sh去生成本次测试样例