create table warehouse
(
    w_id       int,
    w_name     char(10),
    w_street_1 char(20),
    w_street_2 char(20),
    w_city     char(20),
    w_state    char(2),
    w_zip      char(9),
    w_tax      float,
    w_ytd      float
);

load ../../src/test/performance_test/table_data/warehouse.csv into warehouse;

create table district (d_id int, d_w_id int, d_name char(10), d_street_1 char(20), d_street_2 char(20), d_city char(20), d_state char(2), d_zip char(9), d_tax float, d_ytd float, d_next_o_id int);

load ../../src/test/performance_test/table_data/district.csv into district;


create table warehouse (w_id int, w_name char(10), w_street_1 char(20), w_street_2 char(20), w_city char(20), w_state char(2), w_zip char(9), w_tax float, w_ytd float);
create index warehouse(w_id);
create table customer (c_id int, c_d_id int, c_w_id int, c_first char(16), c_middle char(2), c_last char(16), c_street_1 char(20), c_street_2 char(20), c_city char(20), c_state char(2), c_zip char(9), c_phone char(16), c_since char(30), c_credit char(2), c_credit_lim int, c_discount float, c_balance float, c_ytd_payment float, c_payment_cnt int, c_delivery_cnt int, c_data char(50));
create index customer(c_w_id, c_d_id, c_id);



load ../../src/test/performance_test/table_data/test1.csv into customer;
load ../../src/test/performance_test/table_data/test2.csv into warehouse;

select count(*) from customer;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=50 and c_w_id=w_id and c_d_id=10 and c_id=1033;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=50 and c_w_id=w_id and c_d_id=10 and c_id > 0;


# bug:
select c_discount, c_last, c_credit, w_tax from customer, warehouse where c_w_id=w_id;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=50 and c_w_id=w_id;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=1 and c_w_id=w_id and c_d_id=1;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=1 and c_w_id=w_id and c_d_id=1 and c_id > 0;

1,1,1,IF18ewTwdBhWe6V2,OE,BARRBARRBARR,20WNNSTuVGNwCF4tF75O,oRney4Fup7fqKmaqipTg,fXeIdMPdHo0NiIFnwfJZ,dn,sCcQ9Ab0G,9671998595202034,2023-07-22 20:50:31,GC,50000,6.5,10.5,10.5,1,0,DfGCDFQDFh2Mh9b3IrAzkbKu6M3ZBYnAJYzatuXglYoyEVPFfg
