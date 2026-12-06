// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <nscapi/settings/object.hpp>
#include <string>
#include <vector>

namespace nscapi {
namespace settings_objects {

// ============================================================================
// Helper function tests
// ============================================================================

TEST(SettingsObjectHelpersTest, ImportStringEmptyObjectNonEmptyParent) {
  std::string object;
  const std::string parent = "parent_value";
  import_string(object, parent);
  EXPECT_EQ("parent_value", object);
}

TEST(SettingsObjectHelpersTest, ImportStringNonEmptyObjectIgnoresParent) {
  std::string object = "existing_value";
  const std::string parent = "parent_value";
  import_string(object, parent);
  EXPECT_EQ("existing_value", object);
}

TEST(SettingsObjectHelpersTest, ImportStringEmptyObjectEmptyParent) {
  std::string object;
  const std::string parent;
  import_string(object, parent);
  EXPECT_EQ("", object);
}

TEST(SettingsObjectHelpersTest, MakeObjPathBasic) { EXPECT_EQ("/settings/targets/myalias", make_obj_path("/settings/targets", "myalias")); }

TEST(SettingsObjectHelpersTest, MakeObjPathEmptyAlias) { EXPECT_EQ("/settings/targets/", make_obj_path("/settings/targets", "")); }

TEST(SettingsObjectHelpersTest, MakeObjPathEmptyBasePath) { EXPECT_EQ("/myalias", make_obj_path("", "myalias")); }

// ============================================================================
// Mock settings interface for testing
// ============================================================================

class MockSettingsInterface : public settings_helper::settings_impl_interface {
 public:
  virtual ~MockSettingsInterface() = default;

  std::map<std::string, std::map<std::string, std::string>> settings_data;
  std::map<std::string, string_list> sections_data;
  std::map<std::string, string_list> keys_data;
  std::vector<std::string> removed_paths;
  std::vector<std::pair<std::string, std::string>> removed_keys;

  void register_path(std::string path, std::string title, std::string description, bool advanced, bool sample) override {}
  struct registration {
    std::string default_value;
    bool advanced;
  };
  std::map<std::pair<std::string, std::string>, registration> registered;

  void register_key(std::string path, std::string key, std::string type, std::string title, std::string description, std::string defValue, bool advanced,
                    bool sample, bool sensitive) override {
    registered[{path, key}] = {defValue, advanced};
  }
  void register_subkey(std::string path, std::string title, std::string description, bool advanced, bool sample) override {}
  void register_tpl(std::string path, std::string title, std::string icon, std::string description, std::string fields) override {}

  std::string get_string(std::string path, std::string key, std::string def) override {
    const auto path_it = settings_data.find(path);
    if (path_it != settings_data.end()) {
      const auto key_it = path_it->second.find(key);
      if (key_it != path_it->second.end()) {
        return key_it->second;
      }
    }
    return def;
  }

  void set_string(std::string path, std::string key, std::string value) override { settings_data[path][key] = value; }

  string_list get_sections(const std::string path) override {
    const auto it = sections_data.find(path);
    if (it != sections_data.end()) {
      return it->second;
    }
    return {};
  }

  string_list get_keys(std::string path) override {
    const auto it = keys_data.find(path);
    if (it != keys_data.end()) {
      return it->second;
    }
    return {};
  }

  std::string expand_path(std::string key) override { return key; }

  void remove_key(std::string path, std::string key) override { removed_keys.push_back({path, key}); }

  void remove_path(std::string path) override { removed_paths.push_back(path); }

  std::vector<std::string> errors;
  void err(const char* file, int line, std::string message) override { errors.push_back(message); }
  void warn(const char* file, int line, std::string message) override {}
  void info(const char* file, int line, std::string message) override {}
  void debug(const char* file, int line, std::string message) override {}

  // Helper methods for tests
  void set_setting(const std::string& path, const std::string& key, const std::string& value) { settings_data[path][key] = value; }
  void set_keys(const std::string& path, const string_list& keys) { keys_data[path] = keys; }
  void set_sections(const std::string& path, const string_list& sections) { sections_data[path] = sections; }

  void clear() {
    settings_data.clear();
    sections_data.clear();
    keys_data.clear();
    removed_paths.clear();
    removed_keys.clear();
    errors.clear();
  }
};

// ============================================================================
// object_instance_interface tests
// ============================================================================

class ObjectInstanceInterfaceTest : public ::testing::Test {
 protected:
  std::shared_ptr<MockSettingsInterface> mock_;

  void SetUp() override { mock_ = std::make_shared<MockSettingsInterface>(); }

  void TearDown() override { mock_->clear(); }
};

TEST_F(ObjectInstanceInterfaceTest, ConstructorBasic) {
  const object_instance_interface obj("myalias", "/settings/targets");

  EXPECT_EQ("myalias", obj.get_alias());
  EXPECT_EQ("/settings/targets", obj.get_base_path());
  EXPECT_EQ("/settings/targets/myalias", obj.get_path());
  EXPECT_FALSE(obj.is_template());
  EXPECT_FALSE(obj.is_default());
}

TEST_F(ObjectInstanceInterfaceTest, ConstructorDefault) {
  const object_instance_interface obj("default", "/settings/targets");

  EXPECT_EQ("default", obj.get_alias());
  EXPECT_TRUE(obj.is_default());
}

TEST_F(ObjectInstanceInterfaceTest, CopyConstructorFromSharedPtr) {
  const auto parent = std::make_shared<object_instance_interface>("parent_alias", "/settings/targets");
  parent->set_value("parent_value");
  parent->set_property_string("key1", "value1");
  parent->set_property_int("key2", 42);

  object_instance_interface child(parent, "child_alias", "/settings/targets");

  EXPECT_EQ("child_alias", child.get_alias());
  EXPECT_EQ("/settings/targets/child_alias", child.get_path());
  EXPECT_EQ("parent_value", child.get_value());
  EXPECT_EQ("value1", child.get_property_string("key1"));
  EXPECT_EQ("42", child.get_property_string("key2"));
}

TEST_F(ObjectInstanceInterfaceTest, CopyConstructor) {
  object_instance_interface original("original", "/base");
  original.set_value("my_value");
  original.set_property_string("opt1", "val1");
  original.make_template(true);

  object_instance_interface copy(original);

  EXPECT_EQ("original", copy.get_alias());
  EXPECT_EQ("/base", copy.get_base_path());
  EXPECT_EQ("my_value", copy.get_value());
  EXPECT_EQ("val1", copy.get_property_string("opt1"));
  EXPECT_TRUE(copy.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, SetupChangesAliasAndPath) {
  object_instance_interface obj("old_alias", "/old/path");
  obj.setup("new_alias", "/new/path");

  EXPECT_EQ("new_alias", obj.get_alias());
  EXPECT_EQ("/new/path", obj.get_base_path());
  EXPECT_EQ("/new/path/new_alias", obj.get_path());
}

TEST_F(ObjectInstanceInterfaceTest, TemplateManagement) {
  object_instance_interface obj("myalias", "/settings");

  EXPECT_FALSE(obj.is_template());

  obj.make_template(true);
  EXPECT_TRUE(obj.is_template());

  obj.make_template(false);
  EXPECT_FALSE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ValueGetSet) {
  object_instance_interface obj("alias", "/path");

  EXPECT_EQ("", obj.get_value());

  obj.set_value("test_value");
  EXPECT_EQ("test_value", obj.get_value());
}

TEST_F(ObjectInstanceInterfaceTest, SetPropertyString) {
  object_instance_interface obj("alias", "/path");

  obj.set_property_string("mykey", "myvalue");
  EXPECT_TRUE(obj.has_option("mykey"));
  EXPECT_EQ("myvalue", obj.get_property_string("mykey"));
}

TEST_F(ObjectInstanceInterfaceTest, SetPropertyInt) {
  object_instance_interface obj("alias", "/path");

  obj.set_property_int("intkey", 12345);
  EXPECT_TRUE(obj.has_option("intkey"));
  EXPECT_EQ(12345, obj.get_property_int("intkey", 0));
}

TEST_F(ObjectInstanceInterfaceTest, SetPropertyBool) {
  object_instance_interface obj("alias", "/path");

  obj.set_property_bool("boolkey", true);
  EXPECT_TRUE(obj.has_option("boolkey"));
  EXPECT_TRUE(obj.get_property_bool("boolkey", false));

  obj.set_property_bool("boolkey2", false);
  EXPECT_FALSE(obj.get_property_bool("boolkey2", true));
}

TEST_F(ObjectInstanceInterfaceTest, GetPropertyStringDefault) {
  object_instance_interface obj("alias", "/path");

  EXPECT_EQ("default_val", obj.get_property_string("nonexistent", "default_val"));
  EXPECT_EQ("", obj.get_property_string("nonexistent"));
}

TEST_F(ObjectInstanceInterfaceTest, GetPropertyIntDefault) {
  object_instance_interface obj("alias", "/path");

  EXPECT_EQ(999, obj.get_property_int("nonexistent", 999));
}

TEST_F(ObjectInstanceInterfaceTest, GetPropertyBoolDefault) {
  object_instance_interface obj("alias", "/path");

  EXPECT_TRUE(obj.get_property_bool("nonexistent", true));
  EXPECT_FALSE(obj.get_property_bool("nonexistent", false));
}

TEST_F(ObjectInstanceInterfaceTest, HasOption) {
  object_instance_interface obj("alias", "/path");

  EXPECT_FALSE(obj.has_option("key"));
  obj.set_property_string("key", "value");
  EXPECT_TRUE(obj.has_option("key"));
}

TEST_F(ObjectInstanceInterfaceTest, TranslateAddsOption) {
  object_instance_interface obj("alias", "/path");

  obj.translate("translated_key", "translated_value");
  EXPECT_TRUE(obj.has_option("translated_key"));
  EXPECT_EQ("translated_value", obj.get_property_string("translated_key"));
}

TEST_F(ObjectInstanceInterfaceTest, GetOptions) {
  object_instance_interface obj("alias", "/path");

  obj.set_property_string("key1", "val1");
  obj.set_property_string("key2", "val2");

  const auto& options = obj.get_options();
  EXPECT_EQ(2u, options.size());
  EXPECT_NE(options.end(), options.find("key1"));
  EXPECT_NE(options.end(), options.find("key2"));
}

TEST_F(ObjectInstanceInterfaceTest, ToStringContainsAliasAndPath) {
  object_instance_interface obj("myalias", "/mypath");
  obj.set_value("myvalue");
  obj.set_property_string("opt1", "val1");

  std::string str = obj.to_string();
  EXPECT_NE(std::string::npos, str.find("myalias"));
  EXPECT_NE(std::string::npos, str.find("/mypath/myalias"));
  EXPECT_NE(std::string::npos, str.find("myvalue"));
  EXPECT_NE(std::string::npos, str.find("opt1"));
  EXPECT_NE(std::string::npos, str.find("val1"));
}

TEST_F(ObjectInstanceInterfaceTest, SetAlias) {
  object_instance_interface obj("old", "/path");
  obj.set_alias("new");
  EXPECT_EQ("new", obj.get_alias());
}

// ============================================================================
// object_instance_interface::read tests
// ============================================================================

TEST_F(ObjectInstanceInterfaceTest, ReadOnelinerSetsValueFromKey) {
  // When oneliner is true, the read function should read a single key-value pair
  // where the key is the alias and the value is the string value
  mock_->set_setting("/settings/targets", "myalias", "my_test_value");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, true, false);

  EXPECT_EQ("my_test_value", obj.get_value());
}

TEST_F(ObjectInstanceInterfaceTest, ReadOnelinerSetsParentToDefault) {
  // When reading in oneliner mode, parent should be set to "default"
  mock_->set_setting("/settings/targets", "myalias", "value");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, true, false);

  // The parent is set internally - we can verify it indirectly through is_template
  EXPECT_FALSE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerReadsParentSetting) {
  // When oneliner is false, read should get parent from settings
  mock_->set_setting("/settings/targets/myalias", "parent", "custom_parent");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, false, false);

  // Parent is stored internally - object was configured with the setting
  EXPECT_FALSE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerReadsIsTemplateFalse) {
  // When "is template" is false in settings, object should not be template
  mock_->set_setting("/settings/targets/myalias", "is template", "false");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, false, false);

  EXPECT_FALSE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerReadsIsTemplateTrue) {
  // When "is template" is true in settings, object should be template
  mock_->set_setting("/settings/targets/myalias", "is template", "true");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, false, false);

  EXPECT_TRUE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerReadsAlias) {
  // When alias is set in settings, it should update the object's alias
  mock_->set_setting("/settings/targets/myalias", "alias", "new_alias");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, false, false);

  EXPECT_EQ("new_alias", obj.get_alias());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerPreservesAliasWhenNotSet) {
  // When alias is not set in settings, the original alias should be preserved
  object_instance_interface obj("original_alias", "/settings/targets");
  obj.read(mock_, false, false);

  EXPECT_EQ("original_alias", obj.get_alias());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerDefaultParentIsDefault) {
  // When parent is not set, it should default to "default"
  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, false, false);

  // Parent defaults to "default" - object is properly initialized
  EXPECT_FALSE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadOnelinerSampleMode) {
  // Test reading in sample mode with oneliner
  mock_->set_setting("/settings/targets", "sample_alias", "sample_value");

  object_instance_interface obj("sample_alias", "/settings/targets");
  obj.read(mock_, true, true);

  EXPECT_EQ("sample_value", obj.get_value());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerSampleMode) {
  // Test reading in sample mode with non-oneliner
  mock_->set_setting("/settings/targets/sample", "is template", "true");
  mock_->set_setting("/settings/targets/sample", "alias", "sample_alias");

  object_instance_interface obj("sample", "/settings/targets");
  obj.read(mock_, false, true);

  EXPECT_TRUE(obj.is_template());
}

TEST_F(ObjectInstanceInterfaceTest, ReadOnelinerWithEmptyValue) {
  // When the value is empty string, it should be set correctly
  mock_->set_setting("/settings/targets", "myalias", "");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.read(mock_, true, false);

  EXPECT_EQ("", obj.get_value());
}

TEST_F(ObjectInstanceInterfaceTest, ReadNonOnelinerWithAllSettings) {
  // Test reading with all settings configured
  mock_->set_setting("/settings/targets/complete", "parent", "my_parent");
  mock_->set_setting("/settings/targets/complete", "is template", "true");
  mock_->set_setting("/settings/targets/complete", "alias", "complete_alias");

  object_instance_interface obj("complete", "/settings/targets");
  obj.read(mock_, false, false);

  EXPECT_TRUE(obj.is_template());
  EXPECT_EQ("complete_alias", obj.get_alias());
}

TEST_F(ObjectInstanceInterfaceTest, ReadPreservesExistingValue) {
  // Test that read preserves an existing value when reading non-oneliner
  object_instance_interface obj("myalias", "/settings/targets");
  obj.set_value("existing_value");

  obj.read(mock_, false, false);

  EXPECT_EQ("existing_value", obj.get_value());
}

TEST_F(ObjectInstanceInterfaceTest, ReadOnelinerOverwritesValue) {
  // Test that read in oneliner mode can overwrite value from settings
  mock_->set_setting("/settings/targets", "myalias", "new_value");

  object_instance_interface obj("myalias", "/settings/targets");
  obj.set_value("old_value");

  obj.read(mock_, true, false);

  // The settings registry reads the value from settings
  EXPECT_EQ("new_value", obj.get_value());
}

// ============================================================================
// simple_object_factory tests
// ============================================================================

TEST(SimpleObjectFactoryTest, CreateReturnsNewObject) {
  simple_object_factory<object_instance_interface> factory;

  const auto obj = factory.create("myalias", "/settings/targets");

  ASSERT_TRUE(obj != nullptr);
  EXPECT_EQ("myalias", obj->get_alias());
  EXPECT_EQ("/settings/targets", obj->get_base_path());
}

TEST(SimpleObjectFactoryTest, CloneCopiesParent) {
  simple_object_factory<object_instance_interface> factory;

  const auto parent = factory.create("parent", "/settings/targets");
  parent->set_value("parent_value");
  parent->set_property_string("key1", "value1");

  const auto child = factory.clone(parent, "child", "/settings/targets");

  ASSERT_TRUE(child != nullptr);
  EXPECT_EQ("child", child->get_alias());
  EXPECT_EQ("/settings/targets/child", child->get_path());
  EXPECT_EQ("parent_value", child->get_value());
  EXPECT_EQ("value1", child->get_property_string("key1"));
}

// ============================================================================
// object_handler tests
// ============================================================================

class ObjectHandlerTest : public ::testing::Test {
 protected:
  std::shared_ptr<MockSettingsInterface> mock_;
  object_handler<object_instance_interface> handler_;

  void SetUp() override {
    mock_ = std::make_shared<MockSettingsInterface>();
    handler_.set_path("/settings/targets");
  }

  void TearDown() override {
    mock_->clear();
    handler_.clear();
  }
};

TEST_F(ObjectHandlerTest, InitiallyEmpty) {
  EXPECT_TRUE(handler_.empty());
  EXPECT_FALSE(handler_.has_objects());
}

TEST_F(ObjectHandlerTest, SetPath) {
  object_handler<object_instance_interface> h;
  h.set_path("/custom/path");
  // Path is used internally for object creation
  const auto obj = h.add(nullptr, "test", "");
  EXPECT_EQ("/custom/path", obj->get_base_path());
}

TEST_F(ObjectHandlerTest, AddObjectWithoutProxy) {
  const auto obj = handler_.add(nullptr, "myalias", "myvalue");

  ASSERT_TRUE(obj != nullptr);
  EXPECT_EQ("myalias", obj->get_alias());
  EXPECT_EQ("myvalue", obj->get_value());
  EXPECT_FALSE(handler_.empty());
  EXPECT_TRUE(handler_.has_objects());
}

TEST_F(ObjectHandlerTest, AddObjectWithProxy) {
  mock_->set_keys("/settings/targets/myalias", {"key1", "key2"});

  const auto obj = handler_.add(mock_, "myalias", "myvalue");

  ASSERT_TRUE(obj != nullptr);
  EXPECT_EQ("myalias", obj->get_alias());
  EXPECT_FALSE(handler_.empty());
}

TEST_F(ObjectHandlerTest, AddDefaultCreatesTemplate) {
  const auto obj = handler_.add(nullptr, "default", "");

  ASSERT_TRUE(obj != nullptr);
  EXPECT_TRUE(obj->is_template());
  EXPECT_TRUE(handler_.has_object("default"));
  EXPECT_TRUE(handler_.empty());  // Templates don't count as objects
}

TEST_F(ObjectHandlerTest, AddWithForceTemplate) {
  const auto obj = handler_.add(nullptr, "myalias", "", true);

  ASSERT_TRUE(obj != nullptr);
  EXPECT_TRUE(obj->is_template());
  EXPECT_TRUE(handler_.empty());  // Templates don't count as objects
}

TEST_F(ObjectHandlerTest, AddDuplicateReturnsPrevious) {
  const auto first = handler_.add(nullptr, "myalias", "first_value");
  const auto second = handler_.add(nullptr, "myalias", "second_value");

  EXPECT_EQ(first.get(), second.get());
  EXPECT_EQ("first_value", second->get_value());
}

TEST_F(ObjectHandlerTest, HasObject) {
  EXPECT_FALSE(handler_.has_object("myalias"));

  handler_.add(nullptr, "myalias", "");
  EXPECT_TRUE(handler_.has_object("myalias"));
}

TEST_F(ObjectHandlerTest, HasObjectFindsTemplates) {
  handler_.add(nullptr, "default", "");
  EXPECT_TRUE(handler_.has_object("default"));
}

TEST_F(ObjectHandlerTest, FindObject) {
  handler_.add(nullptr, "myalias", "myvalue");

  const auto found = handler_.find_object("myalias");
  ASSERT_TRUE(found != nullptr);
  EXPECT_EQ("myalias", found->get_alias());
  EXPECT_EQ("myvalue", found->get_value());
}

TEST_F(ObjectHandlerTest, FindObjectReturnsNullForMissing) {
  const auto found = handler_.find_object("nonexistent");
  EXPECT_TRUE(found == nullptr);
}

TEST_F(ObjectHandlerTest, FindObjectFindsTemplates) {
  handler_.add(nullptr, "default", "default_value");

  const auto found = handler_.find_object("default");
  ASSERT_TRUE(found != nullptr);
  EXPECT_EQ("default", found->get_alias());
}

TEST_F(ObjectHandlerTest, RemoveByAlias) {
  handler_.add(nullptr, "myalias", "");
  EXPECT_TRUE(handler_.has_object("myalias"));

  const bool removed = handler_.remove("myalias");
  EXPECT_TRUE(removed);
  EXPECT_FALSE(handler_.has_object("myalias"));
}

TEST_F(ObjectHandlerTest, RemoveNonexistentReturnsFalse) {
  const bool removed = handler_.remove("nonexistent");
  EXPECT_FALSE(removed);
}

TEST_F(ObjectHandlerTest, RemoveTemplate) {
  handler_.add(nullptr, "default", "");
  EXPECT_TRUE(handler_.has_object("default"));

  const bool removed = handler_.remove("default");
  EXPECT_TRUE(removed);
  EXPECT_FALSE(handler_.has_object("default"));
}

TEST_F(ObjectHandlerTest, RemoveWithProxy) {
  handler_.add(nullptr, "myalias", "");

  const bool removed = handler_.remove(mock_, "myalias");

  EXPECT_TRUE(removed);
  EXPECT_FALSE(handler_.has_object("myalias"));
  EXPECT_EQ(1u, mock_->removed_paths.size());
  EXPECT_EQ("/settings/targets/myalias", mock_->removed_paths[0]);
  EXPECT_EQ(1u, mock_->removed_keys.size());
  EXPECT_EQ("/settings/targets", mock_->removed_keys[0].first);
  EXPECT_EQ("myalias", mock_->removed_keys[0].second);
}

TEST_F(ObjectHandlerTest, GetObjectList) {
  handler_.add(nullptr, "alias1", "value1");
  handler_.add(nullptr, "alias2", "value2");
  handler_.add(nullptr, "alias3", "value3");

  const auto list = handler_.get_object_list();
  EXPECT_EQ(3u, list.size());
}

TEST_F(ObjectHandlerTest, GetAliasList) {
  handler_.add(nullptr, "alias1", "");
  handler_.add(nullptr, "alias2", "");

  const auto aliases = handler_.get_alias_list();
  EXPECT_EQ(2u, aliases.size());

  bool found1 = false, found2 = false;
  for (const auto& a : aliases) {
    if (a == "alias1") found1 = true;
    if (a == "alias2") found2 = true;
  }
  EXPECT_TRUE(found1);
  EXPECT_TRUE(found2);
}

TEST_F(ObjectHandlerTest, Clear) {
  handler_.add(nullptr, "alias1", "");
  handler_.add(nullptr, "alias2", "");
  handler_.add(nullptr, "default", "");

  EXPECT_FALSE(handler_.empty());

  handler_.clear();

  EXPECT_TRUE(handler_.empty());
  EXPECT_FALSE(handler_.has_object("alias1"));
  EXPECT_FALSE(handler_.has_object("alias2"));
  EXPECT_FALSE(handler_.has_object("default"));
}

TEST_F(ObjectHandlerTest, AddMissingOnlyAddsIfNotExists) {
  handler_.add(nullptr, "existing", "original");

  handler_.add_missing(nullptr, "existing", "new_value");
  handler_.add_missing(nullptr, "new_alias", "new_value");

  const auto existing = handler_.find_object("existing");
  EXPECT_EQ("original", existing->get_value());

  const auto new_obj = handler_.find_object("new_alias");
  ASSERT_TRUE(new_obj != nullptr);
  EXPECT_EQ("new_value", new_obj->get_value());
}

TEST_F(ObjectHandlerTest, EnsureDefaultCreatesDefault) {
  EXPECT_FALSE(handler_.has_object("default"));

  handler_.ensure_default();

  EXPECT_TRUE(handler_.has_object("default"));
}

TEST_F(ObjectHandlerTest, EnsureDefaultDoesNotOverwrite) {
  handler_.add(nullptr, "default", "original_value");

  handler_.ensure_default();

  const auto def = handler_.find_object("default");
  EXPECT_EQ("original_value", def->get_value());
}

TEST_F(ObjectHandlerTest, AddObjectDirect) {
  const auto obj = std::make_shared<object_instance_interface>("direct", "/settings/targets");
  obj->set_value("direct_value");

  handler_.add_object(obj);

  EXPECT_TRUE(handler_.has_object("direct"));
  const auto found = handler_.find_object("direct");
  EXPECT_EQ("direct_value", found->get_value());
}

TEST_F(ObjectHandlerTest, AddObjectDirectWithAlias) {
  const auto obj = std::make_shared<object_instance_interface>("original", "/settings/targets");

  handler_.add_object("custom_alias", obj);

  EXPECT_TRUE(handler_.has_object("custom_alias"));
  EXPECT_FALSE(handler_.has_object("original"));
}

TEST_F(ObjectHandlerTest, AddTemplateDirect) {
  const auto obj = std::make_shared<object_instance_interface>("template1", "/settings/targets");
  EXPECT_FALSE(obj->is_template());

  handler_.add_template(obj);

  EXPECT_TRUE(obj->is_template());
  EXPECT_TRUE(handler_.has_object("template1"));
  EXPECT_TRUE(handler_.empty());  // Templates don't count
}

TEST_F(ObjectHandlerTest, AddTemplateDirectWithAlias) {
  const auto obj = std::make_shared<object_instance_interface>("original", "/settings/targets");

  handler_.add_template("custom_template", obj);

  EXPECT_TRUE(handler_.has_object("custom_template"));
}

TEST_F(ObjectHandlerTest, ToString) {
  handler_.add(nullptr, "obj1", "val1");
  handler_.add(nullptr, "default", "def_val");

  std::string str = handler_.to_string();

  EXPECT_NE(std::string::npos, str.find("Objects:"));
  EXPECT_NE(std::string::npos, str.find("Templates:"));
  EXPECT_NE(std::string::npos, str.find("obj1"));
  EXPECT_NE(std::string::npos, str.find("default"));
}

TEST_F(ObjectHandlerTest, AddWithParentInheritance) {
  // First add a parent template
  handler_.add(nullptr, "parent_template", "parent_value");
  const auto parent = handler_.find_object("parent_template");
  parent->set_property_string("inherited_key", "inherited_value");
  parent->make_template(true);

  // Configure mock to return parent name
  mock_->set_setting("/settings/targets/child", "parent", "parent_template");
  mock_->set_keys("/settings/targets/child", {"parent"});

  // Add child that inherits from parent
  const auto child = handler_.add(mock_, "child", "child_value");

  ASSERT_TRUE(child != nullptr);
  EXPECT_EQ("child", child->get_alias());
  // Child should inherit the option from parent
  EXPECT_EQ("inherited_value", child->get_property_string("inherited_key"));
}

TEST_F(ObjectHandlerTest, TwoTargetParentCycleLoadsWithoutRecursion) {
  // [/settings/targets/a] parent = b and [/settings/targets/b] parent = a used to
  // recurse in add() until the stack overflowed.
  mock_->set_setting("/settings/targets/a", "parent", "b");
  mock_->set_keys("/settings/targets/a", {"parent"});
  mock_->set_setting("/settings/targets/b", "parent", "a");
  mock_->set_keys("/settings/targets/b", {"parent"});

  const auto a = handler_.add(mock_, "a", "");

  ASSERT_TRUE(a != nullptr);
  EXPECT_TRUE(handler_.has_object("a"));
  EXPECT_TRUE(handler_.has_object("b"));
  ASSERT_EQ(1u, mock_->errors.size());
  EXPECT_NE(std::string::npos, mock_->errors[0].find("a -> b -> a"));

  // b closed the cycle, so it is the root a inherits from; loading b on its own
  // afterwards returns the existing object.
  const auto b = handler_.add(mock_, "b", "");
  EXPECT_EQ(b, handler_.find_object("b"));
  EXPECT_EQ(1u, mock_->errors.size());
}

TEST_F(ObjectHandlerTest, ThreeTargetParentCycleLoadsWithoutRecursion) {
  mock_->set_setting("/settings/targets/a", "parent", "b");
  mock_->set_keys("/settings/targets/a", {"parent"});
  mock_->set_setting("/settings/targets/b", "parent", "c");
  mock_->set_keys("/settings/targets/b", {"parent"});
  mock_->set_setting("/settings/targets/c", "parent", "a");
  mock_->set_keys("/settings/targets/c", {"parent"});

  for (const std::string alias : {"a", "b", "c"}) {
    ASSERT_TRUE(handler_.add(mock_, alias, "") != nullptr);
  }

  EXPECT_TRUE(handler_.has_object("a"));
  EXPECT_TRUE(handler_.has_object("b"));
  EXPECT_TRUE(handler_.has_object("c"));
  ASSERT_EQ(1u, mock_->errors.size());
  EXPECT_NE(std::string::npos, mock_->errors[0].find("a -> b -> c -> a"));
}

TEST_F(ObjectHandlerTest, HasObjectsReturnsFalseForOnlyTemplates) {
  handler_.add(nullptr, "default", "");
  handler_.add(nullptr, "template1", "", true);

  EXPECT_FALSE(handler_.has_objects());
  EXPECT_TRUE(handler_.empty());
}

TEST_F(ObjectHandlerTest, HasObjectsReturnsTrueForObjects) {
  handler_.add(nullptr, "regular_object", "");

  EXPECT_TRUE(handler_.has_objects());
  EXPECT_FALSE(handler_.empty());
}

struct test_object : object_instance_interface {
  test_object(const std::string& alias, const std::string& base_path) : object_instance_interface(alias, base_path) {}

  void read(settings_helper::settings_impl_interface_ptr proxy, bool oneliner, bool is_sample) override {
    object_instance_interface::read(proxy, oneliner, is_sample);

    settings_helper::settings_registry settings(proxy);
    settings_helper::path_extension root_path = settings.path(get_path());
    if (is_sample) root_path.set_sample();

    if (oneliner) return;

    root_path.add_path()("alias: " + get_alias(), "The configuration section for the " + get_alias() + " alias");

    root_path.add_key()
        .add_string("key1", settings_helper::string_fun_key([this](const auto& value) { this->set_property_string("key1", value); }, "cannot-be-inherited"), "",
                    "")
        .add_string("key2", settings_helper::string_fun_key([this](const auto& value) { this->set_property_string("key2", value); }), "", "")
        .add_string("key3", settings_helper::string_fun_key([this](const auto& value) { this->set_property_string("key3", value); }), "", "")

        ;

    settings.register_all();
    settings.notify();
  }
};

typedef object_handler<test_object> test_object_handler;

TEST_F(ObjectInstanceInterfaceTest, FullObjectExample) {
  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: default, value: sample_value, options : { key1=cannot-be-inherited, "
      "} }",
      obj->to_string());
}

TEST_F(ObjectInstanceInterfaceTest, FullObjectExampleOverride) {
  mock_->set_setting("/settings/targets/sample_alias", "key1", "foo1");
  mock_->set_setting("/settings/targets/sample_alias", "key2", "foo2");
  mock_->set_setting("/settings/targets/sample_alias", "key3", "foo3");
  mock_->set_keys("/settings/targets/sample_alias", {"key1", "key2", "key3"});

  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: default, value: sample_value, options : { key1=foo1, key2=foo2, "
      "key3=foo3, } }",
      obj->to_string());
}
TEST_F(ObjectInstanceInterfaceTest, FullObjectExampleInheritance) {
  mock_->set_setting("/settings/targets", "sample_alias", "foobar");
  mock_->set_setting("/settings/targets/sample_alias", "parent", "foo_parent");
  mock_->set_keys("/settings/targets/sample_alias", {"parent"});

  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: foo_parent, value: sample_value, options : { "
      "key1=cannot-be-inherited, } }",
      obj->to_string());
}

TEST_F(ObjectInstanceInterfaceTest, FullObjectExampleInheritanceParentOverrides) {
  mock_->set_setting("/settings/targets/foo_parent", "key1", "parent1");
  mock_->set_setting("/settings/targets/foo_parent", "key2", "parent2");
  mock_->set_setting("/settings/targets/foo_parent", "key3", "parent3");
  mock_->set_keys("/settings/targets/foo_parent", {"key1", "key2", "key3"});

  mock_->set_setting("/settings/targets/sample_alias", "parent", "foo_parent");
  mock_->set_keys("/settings/targets/sample_alias", {"parent"});

  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: foo_parent, value: sample_value, options : { "
      "key1=cannot-be-inherited, key2=parent2, key3=parent3, } }",
      obj->to_string());
}

TEST_F(ObjectInstanceInterfaceTest, FullObjectExampleInheritanceChildOverrides) {
  mock_->set_setting("/settings/targets/sample_alias", "parent", "foo_parent");
  mock_->set_setting("/settings/targets/sample_alias", "key1", "foo1");
  mock_->set_setting("/settings/targets/sample_alias", "key2", "foo2");
  mock_->set_setting("/settings/targets/sample_alias", "key3", "foo3");
  mock_->set_keys("/settings/targets/sample_alias", {"parent", "key1", "key2", "key3"});

  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: foo_parent, value: sample_value, options : { key1=foo1, key2=foo2, "
      "key3=foo3, } }",
      obj->to_string());
}

TEST_F(ObjectInstanceInterfaceTest, FullObjectExampleInheritanceBothOverrides) {
  mock_->set_setting("/settings/targets/foo_parent", "key1", "parent1");
  mock_->set_setting("/settings/targets/foo_parent", "key2", "parent2");
  mock_->set_keys("/settings/targets/foo_parent", {"key1", "key2"});
  mock_->set_setting("/settings/targets/sample_alias", "parent", "foo_parent");
  mock_->set_setting("/settings/targets/sample_alias", "key3", "child3");
  mock_->set_keys("/settings/targets/sample_alias", {"parent", "key2", "key3"});

  test_object_handler objects;
  objects.set_path("/settings/targets");
  objects.add(mock_, "sample_alias", "sample_value");
  const auto obj = objects.find_object("sample_alias");
  EXPECT_EQ(
      "{alias: sample_alias, path: /settings/targets/sample_alias, is_tpl: false, parent: foo_parent, value: sample_value, options : { "
      "key1=cannot-be-inherited, key2=parent2, key3=child3, } }",
      obj->to_string());
}

// ============================================================================
// Objects that inherit their settings (client targets opt in to this)
// ============================================================================

struct inheriting_test_object : test_object {
  inheriting_test_object(const std::string& alias, const std::string& base_path) : test_object(alias, base_path) {}
  bool inherits_settings() const override { return true; }
};

typedef object_handler<inheriting_test_object> inheriting_object_handler;

class InheritingObjectTest : public ::testing::Test {
 protected:
  std::shared_ptr<MockSettingsInterface> mock_ = std::make_shared<MockSettingsInterface>();
  inheriting_object_handler objects_;
  const std::string base_ = "/settings/targets";

  void SetUp() override { objects_.set_path(base_); }

  void set(const std::string& alias, const std::map<std::string, std::string>& values) {
    MockSettingsInterface::string_list keys;
    for (const auto& kv : values) {
      mock_->set_setting(base_ + "/" + alias, kv.first, kv.second);
      keys.push_back(kv.first);
    }
    mock_->set_keys(base_ + "/" + alias, keys);
  }
  std::shared_ptr<inheriting_test_object> load(const std::string& alias, const std::string& value = "") {
    objects_.add(mock_, alias, value);
    return objects_.find_object(alias);
  }
};

TEST_F(InheritingObjectTest, TheRootFallsBackToTheBuiltInDefault) {
  const auto obj = load("default");
  EXPECT_EQ(obj->get_property_string("key1"), "cannot-be-inherited");
  EXPECT_FALSE(obj->has_option("key2"));
}

TEST_F(InheritingObjectTest, AKeyWithADefaultComesFromTheParent) {
  // The defect this fixes: key1 is registered with a default, and a child
  // that left it out was reset to that default instead of keeping default's.
  set("default", {{"key1", "from-default"}, {"key2", "two"}});
  set("child", {{"key3", "three"}});

  const auto obj = load("child");
  EXPECT_EQ(obj->get_property_string("key1"), "from-default");
  EXPECT_EQ(obj->get_property_string("key2"), "two");
  EXPECT_EQ(obj->get_property_string("key3"), "three");
  EXPECT_EQ(objects_.find_object("default")->get_property_string("key1"), "from-default") << "the root is read as before";
}

TEST_F(InheritingObjectTest, AOneLineTargetInheritsTooAndKeepsItsValue) {
  set("default", {{"key1", "from-default"}});
  const auto obj = load("short", "host:1234");
  EXPECT_EQ(obj->get_property_string("key1"), "from-default");
  EXPECT_EQ(obj->get_value(), "host:1234");
}

TEST_F(InheritingObjectTest, TheChildsOwnValueWins) {
  set("default", {{"key1", "from-default"}, {"key2", "two"}});
  set("child", {{"key1", "mine"}});

  const auto obj = load("child");
  EXPECT_EQ(obj->get_property_string("key1"), "mine");
  EXPECT_EQ(obj->get_property_string("key2"), "two");
}

TEST_F(InheritingObjectTest, AnEmptyValueTheChildWritesStillOverrides) {
  set("default", {{"key1", "from-default"}});
  set("child", {{"key1", ""}});

  EXPECT_EQ(load("child")->get_property_string("key1"), "");
}

TEST_F(InheritingObjectTest, ValuesComeDownAWholeChain) {
  // default -> tpl -> leaf: the leaf takes tpl's value where tpl set one, and
  // default's where only default did.
  set("default", {{"key1", "d1"}, {"key2", "d2"}, {"key3", "d3"}});
  set("tpl", {{"is template", "true"}, {"key2", "t2"}});
  set("leaf", {{"parent", "tpl"}, {"key3", "l3"}});

  const auto obj = load("leaf");
  EXPECT_EQ(obj->get_property_string("key1"), "d1");
  EXPECT_EQ(obj->get_property_string("key2"), "t2");
  EXPECT_EQ(obj->get_property_string("key3"), "l3");
}

TEST_F(InheritingObjectTest, TheParentsOwnDescriptionIsNotInherited) {
  // `is template` and `alias` say what the object itself is: the child of a
  // template is a target, and keeps its own name.
  set("tpl", {{"is template", "true"}, {"alias", "renamed-template"}, {"key1", "t1"}});
  set("leaf", {{"parent", "tpl"}});

  const auto obj = load("leaf");
  ASSERT_TRUE(obj);
  EXPECT_FALSE(obj->is_template());
  EXPECT_EQ(obj->get_alias(), "leaf");
  EXPECT_EQ(obj->get_property_string("key1"), "t1");
  EXPECT_EQ(objects_.get_alias_list(), std::list<std::string>{"leaf"});
}

TEST_F(InheritingObjectTest, ARootThatNamesNoParentUsesTheBuiltIns) {
  set("default", {{"key1", "from-default"}});
  set("loner", {{"parent", ""}, {"key2", "two"}});

  const auto obj = load("loner");
  EXPECT_EQ(obj->get_property_string("key1"), "cannot-be-inherited");
}

TEST(InheritingSettingsProxy, OnlyAChildsOwnSectionKeepsMissingKeys) {
  auto mock = std::make_shared<MockSettingsInterface>();
  effective_settings_map effective;
  inheriting_settings_proxy child(mock, "/t/child", &effective, true);
  inheriting_settings_proxy root(mock, "/t/default", &effective, false);

  EXPECT_TRUE(child.inherits_missing_keys("/t/child"));
  EXPECT_TRUE(child.inherits_missing_keys("/t/child/sub"));
  EXPECT_FALSE(child.inherits_missing_keys("/t/childish")) << "a sibling whose name merely starts the same is not ours";
  EXPECT_FALSE(child.inherits_missing_keys("/elsewhere"));
  EXPECT_FALSE(root.inherits_missing_keys("/t/default")) << "a root takes the built-in defaults";
}

TEST(InheritingSettingsProxy, RecordsWhatTheObjectReadsButNeverAnswersWithIt) {
  auto mock = std::make_shared<MockSettingsInterface>();
  mock->set_setting("/t/child", "own", "o");
  effective_settings_map effective = {{{"", "k"}, "parent-k"}};
  inheriting_settings_proxy proxy(mock, "/t/child", &effective, true);

  EXPECT_EQ(proxy.get_string("/t/child", "own", "def"), "o");
  EXPECT_EQ(proxy.get_string("/t/child", "k", "def"), "def") << "an inherited value is kept on the object, not replayed";
  EXPECT_EQ(effective.at({"", "own"}), "o") << "recorded for the object's own children";
  EXPECT_EQ(effective.at({"", "k"}), "parent-k");
  EXPECT_EQ(effective.count({"", "missing"}), 0u);
}

TEST(InheritingSettingsProxy, AChildsKeysAreRegisteredAdvancedWithTheInheritedDefault) {
  // Advanced keeps --add-defaults from writing the built-in value into the
  // child (which would pin it there); the inherited default keeps
  // --remove-defaults from deleting a child's deliberate override.
  auto mock = std::make_shared<MockSettingsInterface>();
  effective_settings_map effective = {{{"", "timeout"}, "60"}, {{"", "password"}, "parent-secret"}};
  inheriting_settings_proxy child(mock, "/t/child", &effective, true);
  inheriting_settings_proxy root(mock, "/t/default", &effective, false);

  child.register_key("/t/child", "timeout", "int", "", "", "30", false, false, false);
  child.register_key("/t/child", "retries", "int", "", "", "3", false, false, false);
  child.register_key("/t/child", "password", "password", "", "", "", false, false, true);
  root.register_key("/t/default", "timeout", "int", "", "", "30", false, false, false);

  EXPECT_EQ(mock->registered.at({"/t/child", "timeout"}).default_value, "60");
  EXPECT_TRUE(mock->registered.at({"/t/child", "timeout"}).advanced);
  EXPECT_EQ(mock->registered.at({"/t/child", "retries"}).default_value, "3") << "nothing inherited: the built-in";
  EXPECT_EQ(mock->registered.at({"/t/child", "password"}).default_value, "") << "a registered default is readable; a secret is not one";
  EXPECT_EQ(mock->registered.at({"/t/default", "timeout"}).default_value, "30");
  EXPECT_FALSE(mock->registered.at({"/t/default", "timeout"}).advanced) << "the root registers as before";
}

TEST_F(InheritingObjectTest, AChildsKeysAreRegisteredWithWhatItInherits) {
  set("default", {{"key1", "from-default"}});
  set("child", {{"key3", "three"}});
  load("child");

  const auto& r = mock_->registered.at({base_ + "/child", "key1"});
  EXPECT_EQ(r.default_value, "from-default");
  EXPECT_TRUE(r.advanced);
  EXPECT_FALSE(mock_->registered.at({base_ + "/default", "key1"}).advanced);
}

TEST(InheritingSettingsProxy, UnwrapReturnsTheProxyUnderneath) {
  auto mock = std::make_shared<MockSettingsInterface>();
  effective_settings_map effective;
  auto wrapped = std::make_shared<inheriting_settings_proxy>(mock, "/t/x", &effective, true);
  EXPECT_EQ(inheriting_settings_proxy::unwrap(wrapped), mock);
  EXPECT_EQ(inheriting_settings_proxy::unwrap(mock), mock);
}

}  // namespace settings_objects
}  // namespace nscapi
