(function_declaration
  body: (block "{" (_)* @function.inside "}")) @function.around

(constructor_declaration
  body: (block "{" (_)* @function.inside "}")) @function.around

(destructor_declaration
  body: (block "{" (_)* @function.inside "}")) @function.around

(type_declaration
  "{" (_)* @class.inside "}") @class.around

(extension_declaration
  "{" (_)* @class.inside "}") @class.around

(line_comment)+ @comment.around
(block_comment) @comment.around
