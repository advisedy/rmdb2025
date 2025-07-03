#! /bin/bash

# make && make unit_test


#t202510616995685@eduxiji.net
#QaWsEdRf@15978
#
#git config credential.helper 'cache --timeout=2592000'

# make rmdb -j4
# rm 001/warehouse 001/warehouse_w_id.idx 001/warehouse_name.idx 001/warehouse_w_id_name.idx
# echo -e "001\n0" > 001/db.meta      
make rmdb -j4
