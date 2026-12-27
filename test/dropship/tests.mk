.PHONY: dropship-test
dropship-test: build/dropship/enabled build/dropship/default
	@build/dropship/enabled
	@build/dropship/default

ds_sources := src/dropship/protocol.cpp src/dropship/operations.cpp src/dropship/client.cpp src/dropship/api.cpp src/dropship/apple.mm src/iap.cpp src/iap_apple.mm
build/dropship/enabled: ds_flags := -DGE_DROPSHIP_GRANTS=1
build/dropship/enabled build/dropship/default: include/ge/hint_input.h src/render/SensorControl.h
build/dropship/enabled build/dropship/default: $(ds_sources) src/main_test.cpp test/dropship/client_test.mm src/dropship/internal.h include/ge/dropship.h src/iap_internal.h src/iap_ledger.h include/ge/iap.h include/ge/UserGesture.h src/GestureDispatch.h
	@mkdir -p build/dropship
	$(CXX) -std=c++20 -DNDEBUG $(ds_flags) -Iinclude -Isrc/dropship -Ivendor/include -Ivendor/github.com/gabime/spdlog/include -Ivendor/github.com/libsdl-org/SDL/include -fobjc-arc $(filter %.cpp %.mm,$^) -framework Foundation -framework Security -o $@
