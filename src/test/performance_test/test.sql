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



load ../../src/test/performance_test/table_data/test1.csv into customer;
load ../../src/test/performance_test/table_data/test2.csv into warehouse;

select count(*) from customer;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=50 and c_w_id=w_id and c_d_id=10 and c_id=1033;

select c_discount, c_last, c_credit, w_tax from customer, warehouse where w_id=50 and c_w_id=w_id and c_d_id=10 and c_id > 0;