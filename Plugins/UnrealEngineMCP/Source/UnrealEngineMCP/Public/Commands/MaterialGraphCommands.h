#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * Material graph commands. Edits are in memory and undoable; nothing is saved. Expressions are identified by their
 * object name (expression_id, e.g. MaterialExpressionConstant_0), which get_material_graph returns.
 *  - get_material_graph                 : read every expression, its inputs and the material's property connections
 *  - add_material_expression            : add an expression (optionally setting properties)
 *  - delete_material_expression         : remove an expression
 *  - set_material_expression_property   : set a property on an expression (e.g. R on a Constant, ParameterName)
 *  - connect_material_expressions       : wire one expression's output to another's input
 *  - connect_material_property          : wire an expression's output to a material property (BaseColor, ...); an empty
 *                                         from_id clears the property
 *  - recompile_material                 : recompile the shaders (slow; do it once after a batch of edits)
 *  - set_material_instance_parameter    : set a scalar, vector, texture or static switch parameter on an instance
 */
class UNREALENGINEMCP_API FMaterialGraphCommands
{
public:
	TSharedPtr<FJsonObject> HandleCommand(const FString& CommandType, const TSharedPtr<FJsonObject>& Params);
};
