# CMake generated Testfile for 
# Source directory: /home/rohit/projects/distributed-kv/tests/unit
# Build directory: /home/rohit/projects/distributed-kv/build/release/tests/unit
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[kv_store]=] "/home/rohit/projects/distributed-kv/build/release/tests/unit/test_kv_store")
set_tests_properties([=[kv_store]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;7;add_test;/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;0;")
add_test([=[protocol]=] "/home/rohit/projects/distributed-kv/build/release/tests/unit/test_protocol")
set_tests_properties([=[protocol]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;13;add_test;/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;0;")
add_test([=[wal]=] "/home/rohit/projects/distributed-kv/build/release/tests/unit/test_wal")
set_tests_properties([=[wal]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;19;add_test;/home/rohit/projects/distributed-kv/tests/unit/CMakeLists.txt;0;")
